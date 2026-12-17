#include "Rendering/Core/RendererStats.h"
#include "Rendering/Context/FrameSubmissionTelemetry.h"
#include "Rendering/Data/DrawCallOptimizationStats.h"
#include "Profiling/Profiler.h"

#include <algorithm>

namespace NLS::Render
{
namespace
{
    template <size_t Count>
    void AccumulateArray(
        std::array<uint64_t, Count>& target,
        const std::array<uint64_t, Count>& source)
    {
        for (size_t index = 0u; index < Count; ++index)
            target[index] += source[index];
    }

    template<typename TTelemetry>
    uint64_t ResolveBlockedFrameCount(const TTelemetry& telemetry)
    {
        if constexpr (requires { telemetry.blockedPublishCount; })
            return telemetry.blockedPublishCount;
        else
            return telemetry.blockedFrameCount;
    }

    template<typename TTelemetry>
    void ApplyThreadedFrameTelemetryFields(const TTelemetry& telemetry, FrameInfo& frameInfo)
    {
        frameInfo.inFlightFrameCount = telemetry.inFlightFrameCount;
        frameInfo.blockedFrameCount = ResolveBlockedFrameCount(telemetry);
        frameInfo.reservedSlotWaitCount = telemetry.reservedSlotWaitCount;
        frameInfo.reservedSlotWaitTimeoutCount = telemetry.reservedSlotWaitTimeoutCount;
        frameInfo.reservedSlotWaitTotalNs = telemetry.reservedSlotWaitTotalNs;
        frameInfo.reservedSlotWaitMaxNs = telemetry.reservedSlotWaitMaxNs;
        frameInfo.publishState = telemetry.publishState;
        frameInfo.retirementState = telemetry.retirementState;
        frameInfo.descriptorMainlineActive = telemetry.descriptorMainlineActive;
        frameInfo.pipelineMainlineActive = telemetry.pipelineMainlineActive;
        frameInfo.transientLifetimeMainlineActive = telemetry.transientLifetimeMainlineActive;
        frameInfo.retirementMainlineActive = telemetry.retirementMainlineActive;
        frameInfo.descriptorBypassCount = telemetry.descriptorBypassCount;
        frameInfo.pipelineBypassCount = telemetry.pipelineBypassCount;
        frameInfo.transientLifetimeBypassCount = telemetry.transientLifetimeBypassCount;
        frameInfo.retirementBypassCount = telemetry.retirementBypassCount;
        frameInfo.transientTextureRegistrationCount = telemetry.transientTextureRegistrationCount;
        frameInfo.transientBufferRegistrationCount = telemetry.transientBufferRegistrationCount;
        frameInfo.retiredTransientTextureCount = telemetry.retiredTransientTextureCount;
        frameInfo.retiredTransientBufferCount = telemetry.retiredTransientBufferCount;
        frameInfo.descriptorTransientPeak = telemetry.descriptorTransientPeak;
        frameInfo.descriptorAllocationFailures = telemetry.descriptorAllocationFailures;
        frameInfo.pipelineCacheGraphicsHits = telemetry.pipelineCacheGraphicsHits;
        frameInfo.pipelineCacheGraphicsMisses = telemetry.pipelineCacheGraphicsMisses;
        frameInfo.pipelineCacheGraphicsStores = telemetry.pipelineCacheGraphicsStores;
        frameInfo.pipelineCacheGraphicsEntries = telemetry.pipelineCacheGraphicsEntries;
        frameInfo.pipelineCacheComputeHits = telemetry.pipelineCacheComputeHits;
        frameInfo.pipelineCacheComputeMisses = telemetry.pipelineCacheComputeMisses;
        frameInfo.pipelineCacheComputeStores = telemetry.pipelineCacheComputeStores;
        frameInfo.pipelineCacheComputeEntries = telemetry.pipelineCacheComputeEntries;
        frameInfo.parallelCommandWorkUnitCount = telemetry.parallelCommandWorkUnitCount;
        frameInfo.parallelRecordingWorkerCount = telemetry.parallelRecordingWorkerCount;
        frameInfo.parallelFallbackReason = telemetry.parallelFallbackReason;
        frameInfo.deviceLostDetected = telemetry.deviceLostDetected;
        frameInfo.deviceLostReason = telemetry.deviceLostReason;
        frameInfo.unsafeGpuWorkQuarantined = telemetry.unsafeGpuWorkQuarantined;
        frameInfo.unsafeGpuWorkQuarantineReason = telemetry.unsafeGpuWorkQuarantineReason;
    }
}

void RendererStats::BeginFrame()
{
    std::lock_guard lock(m_statsMutex);
    m_frameInfo.batchCount = 0u;
    m_frameInfo.instanceCount = 0u;
    m_frameInfo.polyCount = 0u;
    m_frameInfo.vertexCount = 0u;
    m_frameInfo.inFlightFrameCount = 0u;
    m_frameInfo.blockedFrameCount = 0u;
    m_frameInfo.reservedSlotWaitCount = 0u;
    m_frameInfo.reservedSlotWaitTimeoutCount = 0u;
    m_frameInfo.reservedSlotWaitTotalNs = 0u;
    m_frameInfo.reservedSlotWaitMaxNs = 0u;
    m_frameInfo.publishState = FramePublishState::Direct;
    m_frameInfo.retirementState = FrameRetirementState::Direct;
    m_frameInfo.descriptorMainlineActive = false;
    m_frameInfo.pipelineMainlineActive = false;
    m_frameInfo.transientLifetimeMainlineActive = false;
    m_frameInfo.retirementMainlineActive = false;
    m_frameInfo.descriptorBypassCount = 0u;
    m_frameInfo.pipelineBypassCount = 0u;
    m_frameInfo.transientLifetimeBypassCount = 0u;
    m_frameInfo.retirementBypassCount = 0u;
    m_frameInfo.transientTextureRegistrationCount = 0u;
    m_frameInfo.transientBufferRegistrationCount = 0u;
    m_frameInfo.retiredTransientTextureCount = 0u;
    m_frameInfo.retiredTransientBufferCount = 0u;
    m_frameInfo.descriptorTransientPeak = 0u;
    m_frameInfo.descriptorAllocationFailures = 0u;
    m_frameInfo.pipelineCacheGraphicsHits = 0u;
    m_frameInfo.pipelineCacheGraphicsMisses = 0u;
    m_frameInfo.pipelineCacheGraphicsStores = 0u;
    m_frameInfo.pipelineCacheGraphicsEntries = 0u;
    m_frameInfo.pipelineCacheComputeHits = 0u;
    m_frameInfo.pipelineCacheComputeMisses = 0u;
    m_frameInfo.pipelineCacheComputeStores = 0u;
    m_frameInfo.pipelineCacheComputeEntries = 0u;
    m_frameInfo.parseSceneCallCount = 0u;
    m_frameInfo.parsedOpaqueDrawableCount = 0u;
    m_frameInfo.parsedTransparentDrawableCount = 0u;
    m_frameInfo.parsedSkyboxDrawableCount = 0u;
    m_frameInfo.gBufferMaterialSyncCount = 0u;
    m_frameInfo.gBufferMaterialResolveHitCount = 0u;
    m_frameInfo.gBufferMaterialResolveMissCount = 0u;
    m_frameInfo.preparedRecordedDrawStaticBaseCacheHitCount = 0u;
    m_frameInfo.preparedRecordedDrawStaticBaseCacheMissCount = 0u;
    m_frameInfo.preparedRecordedDrawStaticBaseFastPathHitCount = 0u;
    m_frameInfo.preparedRecordedDrawStaticBaseFastPathMissCount = 0u;
    m_frameInfo.renderBindingSetCreationCount = 0u;
    m_frameInfo.renderSnapshotBufferCreationCount = 0u;
    m_frameInfo.rawVisibleObjectCount = 0u;
    m_frameInfo.submittedSceneDrawCount = 0u;
    m_frameInfo.dynamicInstanceGroupCount = 0u;
    m_frameInfo.largestInstanceGroupSize = 0u;
    m_frameInfo.cachedCommandRebuildCount = 0u;
    m_frameInfo.opaqueSortTokenHitCount = 0u;
    m_frameInfo.opaqueSortTokenRebuildCount = 0u;
    m_frameInfo.objectDataRevisionReuseHitCount = 0u;
    m_frameInfo.objectDataRevisionReuseFallbackCount = 0u;
    m_frameInfo.objectDataRevisionDescriptorFallbackCount = 0u;
    m_frameInfo.objectDataRevisionMetadataUnavailableCount = 0u;
    m_frameInfo.objectDataRevisionMetadataUninitializedCount = 0u;
    m_frameInfo.objectDataRevisionMetadataMismatchCount = 0u;
    m_frameInfo.objectDataRevisionMetadataInvalidCount = 0u;
    m_frameInfo.objectDataRevisionStableIdentityMismatchCount = 0u;
    m_frameInfo.objectDataRevisionTransformMismatchCount = 0u;
    m_frameInfo.objectDataRevisionObjectIndexMismatchCount = 0u;
    m_frameInfo.objectDataRevisionObjectCountMismatchCount = 0u;
    m_frameInfo.objectDataFastPathHitCount = 0u;
    m_frameInfo.objectDataFastPathFallbackCount = 0u;
    m_frameInfo.drawCommandCopyCount = 0u;
    m_frameInfo.drawCommandMoveCount = 0u;
    m_frameInfo.objectDataOverflowDroppedObjectCount = 0u;
    m_frameInfo.parallelCommandWorkUnitCount = 0u;
    m_frameInfo.parallelRecordingWorkerCount = 0u;
    m_frameInfo.parallelFallbackReason.clear();
    m_frameInfo.deviceLostDetected = false;
    m_frameInfo.deviceLostReason.clear();
    m_frameInfo.unsafeGpuWorkQuarantined = false;
    m_frameInfo.unsafeGpuWorkQuarantineReason.clear();
    m_frameInfo.picking = {};
    m_frameInfo.largeScene = {};
    m_isFrameInfoValid = false;
}

void RendererStats::EndFrame()
{
    uint64_t batches = 0u;
    uint64_t instances = 0u;
    uint64_t triangles = 0u;
    uint64_t vertices = 0u;
    {
        std::lock_guard lock(m_statsMutex);
        m_isFrameInfoValid = true;
        batches = m_frameInfo.batchCount;
        instances = m_frameInfo.instanceCount;
        triangles = m_frameInfo.polyCount;
        vertices = m_frameInfo.vertexCount;
    }
    // Feed the shared profiler facade so the editor panel (and any future counter
    // destination) sees the same per-frame rendering totals. No-ops when profiling is
    // disabled.
    Base::Profiler::SubmitCounter("Batches Count", "Render", static_cast<double>(batches));
    Base::Profiler::SubmitCounter("Instances Count", "Render", static_cast<double>(instances));
    Base::Profiler::SubmitCounter("Triangles Count", "Render", static_cast<double>(triangles));
    Base::Profiler::SubmitCounter("Vertices Count", "Render", static_cast<double>(vertices));
}

void RendererStats::RecordSubmittedDraw(const Drawable& drawable, const uint32_t instanceCount)
{
    std::lock_guard lock(m_statsMutex);
    if (drawable.mesh == nullptr || drawable.material == nullptr || instanceCount == 0u)
        return;

    constexpr uint32_t kVertexCountPerPolygon = 3u;

    ++m_frameInfo.batchCount;
    m_frameInfo.instanceCount += instanceCount;
    m_frameInfo.polyCount += (drawable.mesh->GetIndexCount() / kVertexCountPerPolygon) * instanceCount;
    const auto drawableVertexCount = drawable.vertexCount != 0u
        ? drawable.vertexCount
        : drawable.mesh->GetVertexCount();
    m_frameInfo.vertexCount += drawableVertexCount * instanceCount;
}

void RendererStats::RecordSceneParse(
    const uint64_t opaqueCount,
    const uint64_t transparentCount,
    const uint64_t skyboxCount)
{
    std::lock_guard lock(m_statsMutex);
    ++m_frameInfo.parseSceneCallCount;
    m_frameInfo.parsedOpaqueDrawableCount = opaqueCount;
    m_frameInfo.parsedTransparentDrawableCount = transparentCount;
    m_frameInfo.parsedSkyboxDrawableCount = skyboxCount;
}

void RendererStats::RecordGBufferMaterialSync()
{
    std::lock_guard lock(m_statsMutex);
    ++m_frameInfo.gBufferMaterialSyncCount;
}

void RendererStats::RecordGBufferMaterialResolve(const bool hit)
{
    std::lock_guard lock(m_statsMutex);
    if (hit)
        ++m_frameInfo.gBufferMaterialResolveHitCount;
    else
        ++m_frameInfo.gBufferMaterialResolveMissCount;
}

void RendererStats::RecordPreparedRecordedDrawStaticBaseCache(const bool hit)
{
    std::lock_guard lock(m_statsMutex);
    if (hit)
    {
        ++m_frameInfo.preparedRecordedDrawStaticBaseCacheHitCount;
        ++m_cumulativeFrameInfo.preparedRecordedDrawStaticBaseCacheHitCount;
    }
    else
    {
        ++m_frameInfo.preparedRecordedDrawStaticBaseCacheMissCount;
        ++m_cumulativeFrameInfo.preparedRecordedDrawStaticBaseCacheMissCount;
    }
}

void RendererStats::RecordRenderBindingSetCreation(const uint64_t count)
{
    std::lock_guard lock(m_statsMutex);
    m_frameInfo.renderBindingSetCreationCount += count;
    m_cumulativeFrameInfo.renderBindingSetCreationCount += count;
}

void RendererStats::RecordRenderSnapshotBufferCreation(const uint64_t count)
{
    std::lock_guard lock(m_statsMutex);
    m_frameInfo.renderSnapshotBufferCreationCount += count;
    m_cumulativeFrameInfo.renderSnapshotBufferCreationCount += count;
}

void RendererStats::RecordDrawCallOptimizationStats(
    const NLS::Render::DrawCallOptimizationStats& stats)
{
    std::lock_guard lock(m_statsMutex);
    m_frameInfo.rawVisibleObjectCount = stats.rawVisibleObjectCount;
    m_frameInfo.submittedSceneDrawCount = stats.submittedSceneDrawCount;
    m_frameInfo.dynamicInstanceGroupCount = stats.dynamicInstanceGroupCount;
    m_frameInfo.largestInstanceGroupSize = stats.largestInstanceGroupSize;
    m_frameInfo.cachedCommandRebuildCount = stats.cachedCommandRebuildCount;
    m_frameInfo.opaqueSortTokenHitCount = stats.opaqueSortTokenHitCount;
    m_frameInfo.opaqueSortTokenRebuildCount = stats.opaqueSortTokenRebuildCount;
    m_frameInfo.objectDataOverflowDroppedObjectCount = stats.objectDataOverflowDroppedObjectCount;
    m_cumulativeFrameInfo.opaqueSortTokenHitCount += stats.opaqueSortTokenHitCount;
    m_cumulativeFrameInfo.opaqueSortTokenRebuildCount += stats.opaqueSortTokenRebuildCount;
    m_cumulativeFrameInfo.objectDataOverflowDroppedObjectCount += stats.objectDataOverflowDroppedObjectCount;
}

void RendererStats::RecordPreparedRecordedDrawStaticBaseFastPath(const bool hit)
{
    std::lock_guard lock(m_statsMutex);
    if (hit)
    {
        ++m_frameInfo.preparedRecordedDrawStaticBaseFastPathHitCount;
        ++m_cumulativeFrameInfo.preparedRecordedDrawStaticBaseFastPathHitCount;
    }
    else
    {
        ++m_frameInfo.preparedRecordedDrawStaticBaseFastPathMissCount;
        ++m_cumulativeFrameInfo.preparedRecordedDrawStaticBaseFastPathMissCount;
    }
}

void RendererStats::RecordObjectDataRevisionReuse(const bool hit)
{
    std::lock_guard lock(m_statsMutex);
    if (hit)
    {
        ++m_frameInfo.objectDataRevisionReuseHitCount;
        ++m_cumulativeFrameInfo.objectDataRevisionReuseHitCount;
    }
    else
    {
        ++m_frameInfo.objectDataRevisionReuseFallbackCount;
        ++m_cumulativeFrameInfo.objectDataRevisionReuseFallbackCount;
    }
}

void RendererStats::RecordObjectDataRevisionFallback(
    const NLS::Render::ObjectDataRevisionFallbackReason reason)
{
    std::lock_guard lock(m_statsMutex);
    auto record = [reason](NLS::Render::FrameInfo& frameInfo)
    {
        switch (reason)
        {
        case NLS::Render::ObjectDataRevisionFallbackReason::Descriptor:
            ++frameInfo.objectDataRevisionDescriptorFallbackCount;
            break;
        case NLS::Render::ObjectDataRevisionFallbackReason::MetadataUnavailable:
            ++frameInfo.objectDataRevisionMetadataUnavailableCount;
            break;
        case NLS::Render::ObjectDataRevisionFallbackReason::MetadataUninitialized:
            ++frameInfo.objectDataRevisionMetadataUninitializedCount;
            break;
        case NLS::Render::ObjectDataRevisionFallbackReason::MetadataInvalid:
            ++frameInfo.objectDataRevisionMetadataMismatchCount;
            ++frameInfo.objectDataRevisionMetadataInvalidCount;
            break;
        case NLS::Render::ObjectDataRevisionFallbackReason::StableIdentityMismatch:
            ++frameInfo.objectDataRevisionMetadataMismatchCount;
            ++frameInfo.objectDataRevisionStableIdentityMismatchCount;
            break;
        case NLS::Render::ObjectDataRevisionFallbackReason::TransformMismatch:
            ++frameInfo.objectDataRevisionMetadataMismatchCount;
            ++frameInfo.objectDataRevisionTransformMismatchCount;
            break;
        case NLS::Render::ObjectDataRevisionFallbackReason::ObjectIndexMismatch:
            ++frameInfo.objectDataRevisionMetadataMismatchCount;
            ++frameInfo.objectDataRevisionObjectIndexMismatchCount;
            break;
        case NLS::Render::ObjectDataRevisionFallbackReason::ObjectCountMismatch:
            ++frameInfo.objectDataRevisionMetadataMismatchCount;
            ++frameInfo.objectDataRevisionObjectCountMismatchCount;
            break;
        }
    };
    record(m_frameInfo);
    record(m_cumulativeFrameInfo);
}

void RendererStats::RecordObjectDataFastPath(const bool hit)
{
    std::lock_guard lock(m_statsMutex);
    if (hit)
    {
        ++m_frameInfo.objectDataFastPathHitCount;
        ++m_cumulativeFrameInfo.objectDataFastPathHitCount;
        return;
    }

    ++m_frameInfo.objectDataFastPathFallbackCount;
    ++m_cumulativeFrameInfo.objectDataFastPathFallbackCount;
}

void RendererStats::RecordDrawCommandCopy(const uint64_t count)
{
    std::lock_guard lock(m_statsMutex);
    m_frameInfo.drawCommandCopyCount += count;
    m_cumulativeFrameInfo.drawCommandCopyCount += count;
}

void RendererStats::RecordDrawCommandMove(const uint64_t count)
{
    std::lock_guard lock(m_statsMutex);
    m_frameInfo.drawCommandMoveCount += count;
    m_cumulativeFrameInfo.drawCommandMoveCount += count;
}


void RendererStats::RecordLargeSceneTelemetry(
    const NLS::Render::LargeSceneTelemetry& telemetry)
{
    std::lock_guard lock(m_statsMutex);
    const auto accumulate = [&telemetry](NLS::Render::LargeSceneTelemetry& target)
    {
        target.registeredPrimitiveCount += telemetry.registeredPrimitiveCount;
        target.staticPrimitiveCount += telemetry.staticPrimitiveCount;
        target.dynamicPrimitiveCount += telemetry.dynamicPrimitiveCount;
        target.unclassifiedPrimitiveCount += telemetry.unclassifiedPrimitiveCount;
        target.spatialCandidateCount += telemetry.spatialCandidateCount;
        target.fullScanCandidateCount += telemetry.fullScanCandidateCount;
        target.visiblePrimitiveCount += telemetry.visiblePrimitiveCount;
        target.visibleMeshCount += telemetry.visibleMeshCount;
        AccumulateArray(target.culledByReason, telemetry.culledByReason);
        AccumulateArray(target.lodSelectionCount, telemetry.lodSelectionCount);
        target.activeHLODClusterCount += telemetry.activeHLODClusterCount;
        target.lodCrossFadeDrawCount += telemetry.lodCrossFadeDrawCount;
        target.occlusionTestCount += telemetry.occlusionTestCount;
        target.occlusionCulledCount += telemetry.occlusionCulledCount;
        target.streamingRequestCount += telemetry.streamingRequestCount;
        target.streamingCommitCount += telemetry.streamingCommitCount;
        target.streamingEvictCount += telemetry.streamingEvictCount;
        target.streamingDependencyCount += telemetry.streamingDependencyCount;
        target.residencyTicketCount = telemetry.residencyTicketCount;
        target.residentCpuBytes = telemetry.residentCpuBytes;
        target.residentGpuBytes = telemetry.residentGpuBytes;
        target.requestedCpuBytes = telemetry.requestedCpuBytes;
        target.requestedGpuBytes = telemetry.requestedGpuBytes;
        target.primitiveRecordsTouched += telemetry.primitiveRecordsTouched;
        target.allocatedPrimitiveSlotCount += telemetry.allocatedPrimitiveSlotCount;
        target.tombstonedPrimitiveSlotCount += telemetry.tombstonedPrimitiveSlotCount;
        target.syncSweepTouchedSlotCount += telemetry.syncSweepTouchedSlotCount;
        target.syncTouchedPrimitiveCount += telemetry.syncTouchedPrimitiveCount;
        target.syncFullSweepCount += telemetry.syncFullSweepCount;
        target.sceneRenderContentRevisionFastPathCount += telemetry.sceneRenderContentRevisionFastPathCount;
        target.boundsDirtyPrimitiveCount += telemetry.boundsDirtyPrimitiveCount;
        target.primitiveSlotReuseCount += telemetry.primitiveSlotReuseCount;
        target.visibilityTestedPrimitiveCount += telemetry.visibilityTestedPrimitiveCount;
        target.visibilityBitsetWordCount += telemetry.visibilityBitsetWordCount;
        target.finalizationTouchedPrimitiveCount += telemetry.finalizationTouchedPrimitiveCount;
        target.finalizationTouchedCommandCount += telemetry.finalizationTouchedCommandCount;
        target.commandOffsetRebuildCount += telemetry.commandOffsetRebuildCount;
        target.rawVisibleDrawCount += telemetry.rawVisibleDrawCount;
        target.submittedDrawCount += telemetry.submittedDrawCount;
        target.dynamicInstanceGroupCount += telemetry.dynamicInstanceGroupCount;
        target.dynamicCandidateCount += telemetry.dynamicCandidateCount;
        target.dynamicRecordsTouched += telemetry.dynamicRecordsTouched;
        target.staticIndexRefitCount += telemetry.staticIndexRefitCount;
        target.staticIndexRebuildCount += telemetry.staticIndexRebuildCount;
        target.staticIndexLastGoodQueryCount += telemetry.staticIndexLastGoodQueryCount;
        target.staticIndexDirtyOverlayCount += telemetry.staticIndexDirtyOverlayCount;
        target.spatialRebuildFallbackCount += telemetry.spatialRebuildFallbackCount;
        target.dynamicIndexUpdateCount += telemetry.dynamicIndexUpdateCount;
        target.syncTimeNs += telemetry.syncTimeNs;
        target.serialVisibilityTimeNs += telemetry.serialVisibilityTimeNs;
        target.parallelVisibilityTimeNs += telemetry.parallelVisibilityTimeNs;
        target.queueFinalizationTimeNs += telemetry.queueFinalizationTimeNs;
        target.visibleDrawableBuildTimeNs += telemetry.visibleDrawableBuildTimeNs;
        target.opaqueQueueFinalizationTimeNs += telemetry.opaqueQueueFinalizationTimeNs;
        target.visibleObjectIndexAssignmentTimeNs += telemetry.visibleObjectIndexAssignmentTimeNs;
        target.hzbBuildTimeNs += telemetry.hzbBuildTimeNs;
        target.hzbHistoryPruneTouchedHandleCount += telemetry.hzbHistoryPruneTouchedHandleCount;
        target.hzbHistoryPruneRemovedHandleCount += telemetry.hzbHistoryPruneRemovedHandleCount;
        target.hzbHistoryPruneRemovedKeyCount += telemetry.hzbHistoryPruneRemovedKeyCount;
        target.hzbHistoryPruneTimeNs += telemetry.hzbHistoryPruneTimeNs;
        target.streamingCommitTimeNs += telemetry.streamingCommitTimeNs;
    };

    accumulate(m_frameInfo.largeScene);
    accumulate(m_cumulativeFrameInfo.largeScene);
}

void RendererStats::RecordPickingDiagnostics(
    const NLS::Render::PickingDiagnostics& diagnostics)
{
    std::lock_guard lock(m_statsMutex);
    auto& target = m_frameInfo.picking;
    target.rebuiltFrames += diagnostics.rebuiltFrames;
    target.reusedFrames += diagnostics.reusedFrames;
    target.hoverBudgetSkips += diagnostics.hoverBudgetSkips;
    target.pendingReadback = target.pendingReadback || diagnostics.pendingReadback;
    target.submittedSerial = std::max(target.submittedSerial, diagnostics.submittedSerial);
    target.readableSerial = std::max(target.readableSerial, diagnostics.readableSerial);
    target.clickMinimumSerial = std::max(target.clickMinimumSerial, diagnostics.clickMinimumSerial);
    target.visiblePickableDrawCount += diagnostics.visiblePickableDrawCount;
}

void RendererStats::RecordTransientPoolTelemetry(
    const NLS::Render::FrameInfo::TransientPoolTelemetry& telemetry)
{
    std::lock_guard lock(m_statsMutex);
    auto& target = m_frameInfo.transientPool;
    // Counters are cumulative in the pool, so replace rather than accumulate.
    target.availableTextureCount = telemetry.availableTextureCount;
    target.pendingRetirementTextureCount = telemetry.pendingRetirementTextureCount;
    target.availableBufferCount = telemetry.availableBufferCount;
    target.pendingRetirementBufferCount = telemetry.pendingRetirementBufferCount;
    target.quarantinedCount = telemetry.quarantinedCount;
    target.cachedTextureBytes = telemetry.cachedTextureBytes;
    target.cachedBufferBytes = telemetry.cachedBufferBytes;
    target.createdTextureCount = telemetry.createdTextureCount;
    target.createdBufferCount = telemetry.createdBufferCount;
    target.reuseTextureCount = telemetry.reuseTextureCount;
    target.reuseBufferCount = telemetry.reuseBufferCount;
    target.retiredTextureCount = telemetry.retiredTextureCount;
    target.retiredBufferCount = telemetry.retiredBufferCount;
    target.quarantined = telemetry.quarantined;
    target.quarantineDiagnostic = telemetry.quarantineDiagnostic;
}

void RendererStats::RecordRdgSelectionTelemetry(
    const NLS::Render::FrameInfo::RdgSelectionTelemetry& telemetry)
{
    std::lock_guard lock(m_statsMutex);
    auto& target = m_frameInfo.rdgSelection;
    // Same convention as the pool: cumulative counters are replaced, not summed.
    target.authoritative = telemetry.authoritative;
    target.rejectedSelectionCount = telemetry.rejectedSelectionCount;
    target.lastRejectionReason = telemetry.lastRejectionReason;
    target.submittedPassCount = telemetry.submittedPassCount;
    target.rdgSelectedPassCount = telemetry.rdgSelectedPassCount;
}

void RendererStats::SetThreadedFrameTelemetry(const NLS::Render::ThreadedFrameTelemetry& telemetry)
{
    std::lock_guard lock(m_statsMutex);
    ApplyThreadedFrameTelemetry(telemetry, m_frameInfo);
    m_lastThreadedFrameInfoTelemetry = m_frameInfo;
}

bool RendererStats::ReuseLastThreadedFrameTelemetry()
{
    std::lock_guard lock(m_statsMutex);
    if (!m_lastThreadedFrameInfoTelemetry.has_value())
        return false;

    ApplyThreadedFrameTelemetryFields(m_lastThreadedFrameInfoTelemetry.value(), m_frameInfo);
    return true;
}

void RendererStats::ApplyThreadedFrameTelemetry(
    const NLS::Render::ThreadedFrameTelemetry& telemetry,
    FrameInfo& frameInfo)
{
    ApplyThreadedFrameTelemetryFields(telemetry, frameInfo);
}

FrameInfo RendererStats::GetFrameInfo() const
{
    std::lock_guard lock(m_statsMutex);
    NLS_ASSERT(m_isFrameInfoValid, "Invalid FrameInfo data! Make sure to retrieve frame info after the frame got fully rendered");
    return m_frameInfo;
}

FrameInfo RendererStats::GetCumulativeFrameInfo() const
{
    std::lock_guard lock(m_statsMutex);
    return m_cumulativeFrameInfo;
}

bool RendererStats::IsFrameInfoValid() const
{
    std::lock_guard lock(m_statsMutex);
    return m_isFrameInfoValid;
}
}
