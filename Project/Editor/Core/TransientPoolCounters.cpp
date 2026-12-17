#include "Core/TransientPoolCounters.h"

#include "Rendering/FrameGraph/TransientResourcePool.h"
#include "Profiling/Profiler.h"
#include "Rendering/Context/DriverAccess.h"

namespace NLS::Editor
{
void SubmitTransientPoolCounters(const NLS::Render::TransientResourcePoolStats& stats)
{
    Base::Profiler::SubmitCounter(
        "Transient Cached Texture Bytes", "Rendering", static_cast<double>(stats.cachedTextureBytes));
    Base::Profiler::SubmitCounter(
        "Transient Cached Buffer Bytes", "Rendering", static_cast<double>(stats.cachedBufferBytes));
    Base::Profiler::SubmitCounter(
        "Transient Texture Reuses", "Rendering", static_cast<double>(stats.reuseTextureCount));
    Base::Profiler::SubmitCounter(
        "Transient Buffer Reuses", "Rendering", static_cast<double>(stats.reuseBufferCount));
    Base::Profiler::SubmitCounter(
        "Transient Texture Reuse Ratio", "Rendering", stats.TextureReuseRatio());
    Base::Profiler::SubmitCounter(
        "Transient Buffer Reuse Ratio", "Rendering", stats.BufferReuseRatio());
}

void SubmitTransientPoolCounters(const NLS::Render::Driver& driver)
{
    const auto diagnostics = NLS::Render::DriverResourceAccess::GetTransientPoolDiagnostics(driver);
    SubmitTransientPoolCounters(diagnostics.stats);
}
}
