#pragma once

#include <mutex>
#include <optional>

#include "Rendering/Data/FrameInfo.h"
#include "Rendering/Entities/Drawable.h"
#include "RenderDef.h"

namespace NLS::Render
{
    struct ThreadedFrameTelemetry;
}

namespace NLS::Render
{
    struct DrawCallOptimizationStats;
}

namespace NLS::Render
{
class NLS_RENDER_API RendererStats
{
public:
    void BeginFrame();
    void EndFrame();
    void RecordSubmittedDraw(const Drawable& drawable, uint32_t instanceCount);
    void RecordSceneParse(uint64_t opaqueCount, uint64_t transparentCount, uint64_t skyboxCount);
    void RecordGBufferMaterialSync();
    void RecordGBufferMaterialResolve(bool hit);
    void RecordPreparedRecordedDrawStaticBaseCache(bool hit);
    void RecordPreparedRecordedDrawStaticBaseFastPath(bool hit);
    void RecordObjectDataRevisionReuse(bool hit);
    void RecordObjectDataRevisionFallback(
        NLS::Render::ObjectDataRevisionFallbackReason reason);
    void RecordObjectDataFastPath(bool hit);
    void RecordDrawCommandCopy(uint64_t count);
    void RecordDrawCommandMove(uint64_t count);
    void RecordRenderBindingSetCreation(uint64_t count = 1u);
    void RecordRenderSnapshotBufferCreation(uint64_t count = 1u);
    void RecordDrawCallOptimizationStats(const NLS::Render::DrawCallOptimizationStats& stats);
    void RecordLargeSceneTelemetry(const NLS::Render::LargeSceneTelemetry& telemetry);
    void RecordPickingDiagnostics(const NLS::Render::PickingDiagnostics& diagnostics);
    void RecordTransientPoolTelemetry(
        const NLS::Render::FrameInfo::TransientPoolTelemetry& telemetry);
    /** Records RDG execution-selection health; a rejection means a silent fallback. */
    void RecordRdgSelectionTelemetry(
        const NLS::Render::FrameInfo::RdgSelectionTelemetry& telemetry);
    void SetThreadedFrameTelemetry(const NLS::Render::ThreadedFrameTelemetry& telemetry);
    bool ReuseLastThreadedFrameTelemetry();
    static void ApplyThreadedFrameTelemetry(
        const NLS::Render::ThreadedFrameTelemetry& telemetry,
        FrameInfo& frameInfo);

    /**
     * Returns a copy rather than a reference.
     *
     * Recording and reading legitimately happen on different threads: the
     * threaded prepared builder records draw and material telemetry on the render
     * thread while the editor panel reads the same counters on the game thread.
     * A reference into mutex-protected storage cannot be handed out safely, so the
     * accessors copy under the lock instead.
     */
    [[nodiscard]] FrameInfo GetFrameInfo() const;
    [[nodiscard]] FrameInfo GetCumulativeFrameInfo() const;
    bool IsFrameInfoValid() const;

private:
    // Guards every member below. All public methods lock for their whole body;
    // they are flat (none calls another public method), so a non-recursive mutex
    // is sufficient.
    mutable std::mutex m_statsMutex;
    bool m_isFrameInfoValid = true;
    FrameInfo m_frameInfo;
    FrameInfo m_cumulativeFrameInfo;
    std::optional<FrameInfo> m_lastThreadedFrameInfoTelemetry;
};
}
