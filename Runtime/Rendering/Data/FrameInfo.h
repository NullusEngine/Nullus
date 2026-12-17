#pragma once

#include <array>
#include <cstdint>
#include <string>
#include "RenderDef.h"
namespace NLS::Render
{
	static constexpr size_t kLargeSceneCullReasonCount = 16u;
	static constexpr size_t kLargeSceneLodSelectionBucketCount = 8u;
	static constexpr size_t kLargeSceneTelemetryScalarFieldCount = 59u;
	static constexpr size_t kLargeSceneTelemetryExpectedSize =
		(kLargeSceneTelemetryScalarFieldCount +
			kLargeSceneCullReasonCount +
			kLargeSceneLodSelectionBucketCount) * sizeof(uint64_t);

	enum class FramePublishState : uint8_t
	{
		Direct = 0,
		Open,
		BackPressured
	};

	enum class FrameRetirementState : uint8_t
	{
		Direct = 0,
		Pending,
		Ready,
		Consumed
	};

	enum class ObjectDataRevisionFallbackReason : uint8_t
	{
		Descriptor = 0,
		MetadataUnavailable,
		MetadataUninitialized,
		MetadataInvalid,
		StableIdentityMismatch,
		TransformMismatch,
		ObjectIndexMismatch,
		ObjectCountMismatch
	};

	struct NLS_RENDER_API LargeSceneTelemetry
	{
		uint64_t registeredPrimitiveCount = 0;
		uint64_t staticPrimitiveCount = 0;
		uint64_t dynamicPrimitiveCount = 0;
		uint64_t unclassifiedPrimitiveCount = 0;
		uint64_t spatialCandidateCount = 0;
		uint64_t fullScanCandidateCount = 0;
		uint64_t visiblePrimitiveCount = 0;
		uint64_t visibleMeshCount = 0;
		std::array<uint64_t, kLargeSceneCullReasonCount> culledByReason {};
		std::array<uint64_t, kLargeSceneLodSelectionBucketCount> lodSelectionCount {};
		uint64_t activeHLODClusterCount = 0;
		uint64_t lodCrossFadeDrawCount = 0;
		uint64_t occlusionTestCount = 0;
		uint64_t occlusionCulledCount = 0;
		uint64_t streamingRequestCount = 0;
		uint64_t streamingCommitCount = 0;
		uint64_t streamingEvictCount = 0;
		uint64_t streamingDependencyCount = 0;
		uint64_t residencyTicketCount = 0;
		uint64_t residentCpuBytes = 0;
		uint64_t residentGpuBytes = 0;
		uint64_t requestedCpuBytes = 0;
		uint64_t requestedGpuBytes = 0;
		uint64_t primitiveRecordsTouched = 0;
		uint64_t allocatedPrimitiveSlotCount = 0;
		uint64_t tombstonedPrimitiveSlotCount = 0;
		uint64_t syncSweepTouchedSlotCount = 0;
		uint64_t syncTouchedPrimitiveCount = 0;
		uint64_t syncFullSweepCount = 0;
		uint64_t sceneRenderContentRevisionFastPathCount = 0;
		uint64_t boundsDirtyPrimitiveCount = 0;
		uint64_t primitiveSlotReuseCount = 0;
		uint64_t visibilityTestedPrimitiveCount = 0;
		uint64_t visibilityBitsetWordCount = 0;
		uint64_t finalizationTouchedPrimitiveCount = 0;
		uint64_t finalizationTouchedCommandCount = 0;
		uint64_t commandOffsetRebuildCount = 0;
		uint64_t rawVisibleDrawCount = 0;
		uint64_t submittedDrawCount = 0;
		uint64_t dynamicInstanceGroupCount = 0;
		uint64_t dynamicCandidateCount = 0;
		uint64_t dynamicRecordsTouched = 0;
		uint64_t staticIndexRefitCount = 0;
		uint64_t staticIndexRebuildCount = 0;
		uint64_t staticIndexLastGoodQueryCount = 0;
		uint64_t staticIndexDirtyOverlayCount = 0;
		uint64_t spatialRebuildFallbackCount = 0;
		uint64_t dynamicIndexUpdateCount = 0;
		uint64_t syncTimeNs = 0;
		uint64_t serialVisibilityTimeNs = 0;
		uint64_t parallelVisibilityTimeNs = 0;
		uint64_t queueFinalizationTimeNs = 0;
		uint64_t visibleDrawableBuildTimeNs = 0;
		uint64_t opaqueQueueFinalizationTimeNs = 0;
		uint64_t visibleObjectIndexAssignmentTimeNs = 0;
		uint64_t hzbBuildTimeNs = 0;
		uint64_t hzbHistoryPruneTouchedHandleCount = 0;
		uint64_t hzbHistoryPruneRemovedHandleCount = 0;
		uint64_t hzbHistoryPruneRemovedKeyCount = 0;
		uint64_t hzbHistoryPruneTimeNs = 0;
		uint64_t streamingCommitTimeNs = 0;
	};
	static_assert(
		sizeof(LargeSceneTelemetry) == kLargeSceneTelemetryExpectedSize,
		"Update large-scene telemetry aggregation, formatting, and tests when fields change.");

	struct NLS_RENDER_API PickingDiagnostics
	{
		uint64_t rebuiltFrames = 0;
		uint64_t reusedFrames = 0;
		uint64_t hoverBudgetSkips = 0;
		bool pendingReadback = false;
		uint64_t submittedSerial = 0;
		uint64_t readableSerial = 0;
		uint64_t clickMinimumSerial = 0;
		uint64_t visiblePickableDrawCount = 0;
	};

	/**
	* Holds information about a given frame
	*/
	struct NLS_RENDER_API FrameInfo
	{
		uint64_t batchCount = 0;
		uint64_t instanceCount = 0;
		uint64_t polyCount = 0;
		uint64_t vertexCount = 0;
		uint64_t inFlightFrameCount = 0;
		uint64_t blockedFrameCount = 0;
        uint64_t reservedSlotWaitCount = 0;
        uint64_t reservedSlotWaitTimeoutCount = 0;
        uint64_t reservedSlotWaitTotalNs = 0;
        uint64_t reservedSlotWaitMaxNs = 0;
		FramePublishState publishState = FramePublishState::Direct;
		FrameRetirementState retirementState = FrameRetirementState::Direct;
        bool descriptorMainlineActive = false;
        bool pipelineMainlineActive = false;
        bool transientLifetimeMainlineActive = false;
        bool retirementMainlineActive = false;
        uint64_t descriptorBypassCount = 0;
        uint64_t pipelineBypassCount = 0;
        uint64_t transientLifetimeBypassCount = 0;
        uint64_t retirementBypassCount = 0;
        uint64_t transientTextureRegistrationCount = 0;
        uint64_t transientBufferRegistrationCount = 0;
        uint64_t retiredTransientTextureCount = 0;
        uint64_t retiredTransientBufferCount = 0;
        uint64_t descriptorTransientPeak = 0;
        uint64_t descriptorAllocationFailures = 0;
        uint64_t pipelineCacheGraphicsHits = 0;
        uint64_t pipelineCacheGraphicsMisses = 0;
        uint64_t pipelineCacheGraphicsStores = 0;
        uint64_t pipelineCacheGraphicsEntries = 0;
        uint64_t pipelineCacheComputeHits = 0;
        uint64_t pipelineCacheComputeMisses = 0;
        uint64_t pipelineCacheComputeStores = 0;
        uint64_t pipelineCacheComputeEntries = 0;
        uint64_t parseSceneCallCount = 0;
        uint64_t parsedOpaqueDrawableCount = 0;
        uint64_t parsedTransparentDrawableCount = 0;
        uint64_t parsedSkyboxDrawableCount = 0;
        uint64_t gBufferMaterialSyncCount = 0;
        uint64_t gBufferMaterialResolveHitCount = 0;
        uint64_t gBufferMaterialResolveMissCount = 0;
        uint64_t preparedRecordedDrawStaticBaseCacheHitCount = 0;
        uint64_t preparedRecordedDrawStaticBaseCacheMissCount = 0;
        uint64_t preparedRecordedDrawStaticBaseFastPathHitCount = 0;
        uint64_t preparedRecordedDrawStaticBaseFastPathMissCount = 0;
        uint64_t renderBindingSetCreationCount = 0;
        uint64_t renderSnapshotBufferCreationCount = 0;
        uint64_t rawVisibleObjectCount = 0;
        uint64_t submittedSceneDrawCount = 0;
        uint64_t dynamicInstanceGroupCount = 0;
        uint64_t largestInstanceGroupSize = 0;
        uint64_t cachedCommandRebuildCount = 0;
        uint64_t opaqueSortTokenHitCount = 0;
        uint64_t opaqueSortTokenRebuildCount = 0;
        uint64_t objectDataRevisionReuseHitCount = 0;
        uint64_t objectDataRevisionReuseFallbackCount = 0;
        uint64_t objectDataRevisionDescriptorFallbackCount = 0;
        uint64_t objectDataRevisionMetadataUnavailableCount = 0;
        uint64_t objectDataRevisionMetadataUninitializedCount = 0;
        uint64_t objectDataRevisionMetadataMismatchCount = 0;
        uint64_t objectDataRevisionMetadataInvalidCount = 0;
        uint64_t objectDataRevisionStableIdentityMismatchCount = 0;
        uint64_t objectDataRevisionTransformMismatchCount = 0;
        uint64_t objectDataRevisionObjectIndexMismatchCount = 0;
        uint64_t objectDataRevisionObjectCountMismatchCount = 0;
        uint64_t objectDataFastPathHitCount = 0;
        uint64_t objectDataFastPathFallbackCount = 0;
        uint64_t drawCommandCopyCount = 0;
        uint64_t drawCommandMoveCount = 0;
        uint64_t objectDataOverflowDroppedObjectCount = 0;
        uint64_t parallelCommandWorkUnitCount = 0;
        uint64_t parallelRecordingWorkerCount = 0;
        std::string parallelFallbackReason;
        bool deviceLostDetected = false;
        std::string deviceLostReason;
        bool unsafeGpuWorkQuarantined = false;
        std::string unsafeGpuWorkQuarantineReason;
		PickingDiagnostics picking;
		LargeSceneTelemetry largeScene;

		/**
		 * FrameGraph transient pool telemetry.
		 *
		 * Distinguishes logical object counts from pooled memory so a consumer
		 * never adds the same allocation twice: `cachedTextureBytes` is only
		 * memory retained by the pool, not live GPU memory in use.
		 */
		struct TransientPoolTelemetry
		{
			uint64_t availableTextureCount = 0u;
			uint64_t pendingRetirementTextureCount = 0u;
			uint64_t availableBufferCount = 0u;
			uint64_t pendingRetirementBufferCount = 0u;
			uint64_t quarantinedCount = 0u;
			uint64_t cachedTextureBytes = 0u;
			uint64_t cachedBufferBytes = 0u;
			uint64_t createdTextureCount = 0u;
			uint64_t createdBufferCount = 0u;
			uint64_t reuseTextureCount = 0u;
			uint64_t reuseBufferCount = 0u;
			uint64_t retiredTextureCount = 0u;
			uint64_t retiredBufferCount = 0u;
			bool quarantined = false;
			std::string quarantineDiagnostic;
		};
		TransientPoolTelemetry transientPool;

		/**
		 * RDG execution-selection health for this frame.
		 *
		 * A non-zero `rejectedSelectionCount` means RDG and the legacy plan
		 * disagreed about which passes run, and the frame silently fell back to
		 * the legacy plan. That fallback draws the right image but hides a real
		 * divergence, so it must be visible rather than only logged.
		 */
		struct RdgSelectionTelemetry
		{
			bool authoritative = false;
			// Cumulative across the renderer's lifetime, matching how the pool
			// reports its counters.
			uint64_t rejectedSelectionCount = 0u;
			// Most recent rejection reason, empty when the last compile agreed.
			std::string lastRejectionReason;
			// Passes the last compile submitted, and what RDG kept.
			uint64_t submittedPassCount = 0u;
			uint64_t rdgSelectedPassCount = 0u;
		};
		RdgSelectionTelemetry rdgSelection;
	};
}
