#pragma once

#include <algorithm>

#include "RenderDef.h"
#include "Rendering/FrameGraph/TransientResourcePool.h"
#include "Rendering/RHI/Core/RHICommand.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Utils/ResourceStateTracker/ResourceStateTracker.h"

namespace NLS::Render
{
	class Driver;
}

namespace NLS::Render
{
	class RHIDevice;
	class RHICommandBuffer;
}

namespace NLS::Render
{
struct NLS_RENDER_API FrameGraphExecutionContext
	{		NLS::Render::Driver& driver;
		NLS::Render::RHIDevice* device = nullptr;
		NLS::Render::RHICommandBuffer* commandBuffer = nullptr;
		NLS::Render::RHIFrameContext* frameContext = nullptr;
		/**
		 * Optional transient object recycler. Null keeps the original
		 * create/destroy behaviour, so contexts without a driver-bound pool are
		 * unaffected.
		 */
		TransientResourcePool* transientPool = nullptr;

		bool HasExplicitContext() const
		{
			return device != nullptr && commandBuffer != nullptr && frameContext != nullptr;
		}

		/** True when FrameGraph-owned transients may be recycled by the pool. */
		bool CanPoolTransientResources() const
		{
			return transientPool != nullptr && device != nullptr;
		}

		/** Fence proving the owning frame slot's GPU work finished; may be null. */
		std::shared_ptr<NLS::Render::RHIFence> GetFrameRetirementFence() const
		{
			return frameContext != nullptr ? frameContext->frameFence : nullptr;
		}

		/**
		 * Promotes pooled transients whose GPU fence signalled. Safe to call with
		 * a null pool; used once per frame at a known-safe point.
		 */
		void CollectCompletedTransients() const;

		bool CanTrackExplicitResourceState() const
		{
			return commandBuffer != nullptr &&
				frameContext != nullptr &&
				frameContext->resourceStateTracker != nullptr;
		}

		void RegisterTransientBuffer(
			const std::shared_ptr<NLS::Render::RHIBuffer>& buffer,
			uint64_t retireAfterFrameIndex) const
		{
			if (!CanTrackExplicitResourceState())
				return;

			frameContext->resourceStateTracker->RegisterTransientBuffer(buffer, retireAfterFrameIndex);
		}

		void RegisterTransientTexture(
			const std::shared_ptr<NLS::Render::RHITexture>& texture,
			const NLS::Render::RHISubresourceRange& subresourceRange,
			uint64_t retireAfterFrameIndex) const
		{
			if (!CanTrackExplicitResourceState())
				return;

			frameContext->resourceStateTracker->RegisterTransientTexture(
				texture,
				subresourceRange,
				retireAfterFrameIndex);
		}

		void RegisterTransientTextureView(
			const std::shared_ptr<NLS::Render::RHITextureView>& textureView,
			uint64_t retireAfterFrameIndex) const
		{
			if (!CanTrackExplicitResourceState())
				return;

			frameContext->resourceStateTracker->RegisterTransientTextureView(textureView, retireAfterFrameIndex);
		}

		NLS::Render::RHICommandRecordingResult RecordResourceBarriers(
			const NLS::Render::RHIBarrierDesc& requestedBarriers) const
		{
			if (!CanTrackExplicitResourceState())
				return {};

			return RecordResourceBarriers(*commandBuffer, *frameContext, requestedBarriers);
		}

		static NLS::Render::RHICommandRecordingResult RecordResourceBarriers(
			NLS::Render::RHICommandBuffer& commandBuffer,
			NLS::Render::RHIFrameContext& frameContext,
			const NLS::Render::RHIBarrierDesc& requestedBarriers)
		{
			if (frameContext.resourceStateTracker == nullptr)
				return {};

			const auto hasWriteAccess = [](const NLS::Render::AccessMask accessMask)
			{
				constexpr uint32_t kWriteAccessMask =
					static_cast<uint32_t>(NLS::Render::AccessMask::CopyWrite) |
					static_cast<uint32_t>(NLS::Render::AccessMask::ShaderWrite) |
					static_cast<uint32_t>(NLS::Render::AccessMask::ColorAttachmentWrite) |
					static_cast<uint32_t>(NLS::Render::AccessMask::DepthStencilWrite) |
					static_cast<uint32_t>(NLS::Render::AccessMask::HostWrite) |
					static_cast<uint32_t>(NLS::Render::AccessMask::MemoryWrite);
				return (static_cast<uint32_t>(accessMask) & kWriteAccessMask) != 0u;
			};

			auto resolvedBarriers = frameContext.resourceStateTracker->BuildTransitionBarriers(
				requestedBarriers.bufferBarriers,
				requestedBarriers.textureBarriers);
			std::erase_if(
				resolvedBarriers.bufferBarriers,
				[&](const NLS::Render::RHIBufferBarrier& barrier)
				{
					return barrier.buffer == nullptr ||
						(barrier.before == barrier.after &&
						 !hasWriteAccess(barrier.sourceAccessMask) &&
						 !hasWriteAccess(barrier.destinationAccessMask));
				});
			std::erase_if(
				resolvedBarriers.textureBarriers,
				[&](const NLS::Render::RHITextureBarrier& barrier)
				{
					return barrier.texture == nullptr ||
						(barrier.before == barrier.after &&
						 !hasWriteAccess(barrier.sourceAccessMask) &&
						 !hasWriteAccess(barrier.destinationAccessMask));
				});
			if (resolvedBarriers.bufferBarriers.empty() && resolvedBarriers.textureBarriers.empty())
				return {};

			const auto filteredBarriers = commandBuffer.FilterBarrierDesc(resolvedBarriers);
			if (filteredBarriers.bufferBarriers.empty() && filteredBarriers.textureBarriers.empty())
				return {};

			const auto barrierResult = commandBuffer.BarrierChecked(filteredBarriers);
			if (!barrierResult.Succeeded())
				return barrierResult;
			frameContext.resourceStateTracker->Commit(filteredBarriers);
			return {};
		}
	};

	inline void FrameGraphExecutionContext::CollectCompletedTransients() const
	{
		if (transientPool != nullptr)
			transientPool->CollectCompleted();
	}
}
