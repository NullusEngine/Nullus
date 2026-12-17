#include "Rendering/FrameGraph/FrameGraphTexture.h"

#include <Debug/Assertion.h>

#include "Rendering/FrameGraph/FrameGraphExecutionContext.h"
#include "Rendering/FrameGraph/TransientResourcePool.h"

namespace NLS::Render
{
	namespace
	{
		uint64_t GetTransientRetireFrameIndex(const FrameGraphExecutionContext& executionContext)
		{
			return executionContext.frameContext != nullptr
				? executionContext.frameContext->frameIndex
				: 0u;
		}

		struct ExplicitTextureState
		{
			NLS::Render::ResourceState state = NLS::Render::ResourceState::Unknown;
			NLS::Render::PipelineStageMask stageMask = NLS::Render::PipelineStageMask::AllCommands;
			NLS::Render::AccessMask accessMask = NLS::Render::AccessMask::MemoryRead;
		};

		NLS::Render::TextureUsageFlags ToExplicitTextureUsage(const NLS::Render::TextureUsageFlags usage)
		{
			return usage;
		}

		NLS::Render::RHITextureDesc ToExplicitTextureDesc(const FrameGraphTexture::Desc& desc)
		{
			NLS::Render::RHITextureDesc explicitDesc = desc;
			explicitDesc.arrayLayers = NLS::Render::GetTextureLayerCount(desc.dimension, desc.arrayLayers);
			explicitDesc.debugName = !desc.debugName.empty()
				? desc.debugName
				: "FrameGraphTexture";
			if (!explicitDesc.optimizedClearValue.enabled &&
				NLS::Render::HasTextureUsage(desc.usage, NLS::Render::TextureUsageFlags::ColorAttachment))
			{
				explicitDesc.optimizedClearValue = NLS::Render::RHITextureDesc::OptimizedClearValue::Color();
			}
			else if (!explicitDesc.optimizedClearValue.enabled &&
				NLS::Render::HasTextureUsage(desc.usage, NLS::Render::TextureUsageFlags::DepthStencilAttachment))
			{
				explicitDesc.optimizedClearValue = NLS::Render::RHITextureDesc::OptimizedClearValue::DepthStencil();
			}
			return explicitDesc;
		}

		NLS::Render::RHISubresourceRange GetFullSubresourceRange(const std::shared_ptr<NLS::Render::RHITexture>& texture)
		{
			NLS::Render::RHISubresourceRange range;
			if (texture == nullptr)
				return range;

			range.baseMipLevel = 0u;
			range.mipLevelCount = texture->GetDesc().mipLevels;
			range.baseArrayLayer = 0u;
			range.arrayLayerCount = texture->GetDesc().arrayLayers;
			return range;
		}

		ExplicitTextureState GetExplicitTextureReadState(const FrameGraphTexture::Desc& desc)
		{
			if (NLS::Render::HasTextureUsage(desc.usage, NLS::Render::TextureUsageFlags::DepthStencilAttachment) &&
				!NLS::Render::HasTextureUsage(desc.usage, NLS::Render::TextureUsageFlags::Sampled) &&
				!NLS::Render::HasTextureUsage(desc.usage, NLS::Render::TextureUsageFlags::Storage))
			{
				return {
					NLS::Render::ResourceState::DepthRead,
					NLS::Render::PipelineStageMask::DepthStencil,
					NLS::Render::AccessMask::DepthStencilRead
				};
			}

			return {
				NLS::Render::ResourceState::ShaderRead,
				NLS::Render::PipelineStageMask::AllGraphics | NLS::Render::PipelineStageMask::ComputeShader,
				NLS::Render::AccessMask::ShaderRead
			};
		}

		ExplicitTextureState GetExplicitTextureWriteState(const FrameGraphTexture::Desc& desc)
		{
			if (NLS::Render::HasTextureUsage(desc.usage, NLS::Render::TextureUsageFlags::DepthStencilAttachment))
			{
				return {
					NLS::Render::ResourceState::DepthWrite,
					NLS::Render::PipelineStageMask::DepthStencil,
					NLS::Render::AccessMask::DepthStencilWrite
				};
			}

			if (NLS::Render::HasTextureUsage(desc.usage, NLS::Render::TextureUsageFlags::ColorAttachment))
			{
				return {
					NLS::Render::ResourceState::RenderTarget,
					NLS::Render::PipelineStageMask::RenderTarget,
					NLS::Render::AccessMask::ColorAttachmentWrite
				};
			}

			if (NLS::Render::HasTextureUsage(desc.usage, NLS::Render::TextureUsageFlags::Storage))
			{
				return {
					NLS::Render::ResourceState::ShaderWrite,
					NLS::Render::PipelineStageMask::AllGraphics | NLS::Render::PipelineStageMask::ComputeShader,
					NLS::Render::AccessMask::ShaderWrite
				};
			}

			return GetExplicitTextureReadState(desc);
		}
	}

	void FrameGraphTexture::create(const Desc& desc, void* allocator)
	{
		auto* executionContext = static_cast<FrameGraphExecutionContext*>(allocator);
		NLS_ASSERT(executionContext != nullptr, "FrameGraphTexture requires a valid frame graph execution context");
		auto* device = executionContext->device;
		NLS_ASSERT(device != nullptr, "FrameGraphTexture requires an explicit RHIDevice in formal-only mode.");

		if (explicitTexture != nullptr)
		{
			if (explicitView == nullptr)
			{
				NLS::Render::RHITextureViewDesc viewDesc;
				viewDesc.format = explicitTexture->GetDesc().format;
				viewDesc.debugName = !desc.debugName.empty()
					? desc.debugName + "View"
					: "FrameGraphTextureView";
				explicitView = device->CreateTextureView(explicitTexture, viewDesc);
				executionContext->RegisterTransientTextureView(
					explicitView,
					GetTransientRetireFrameIndex(*executionContext));
			}
			return;
		}

		// Transients from earlier frames can only be reused once their GPU
		// fence signalled; FrameGraph never assumes a frame-count timeout.
		if (executionContext->CanPoolTransientResources())
			executionContext->transientPool->CollectCompleted();

		const auto explicitDesc = ToExplicitTextureDesc(desc);
		pooledTransient = executionContext->CanPoolTransientResources();
		if (pooledTransient)
			explicitTexture = executionContext->transientPool->AcquireTexture(*device, explicitDesc);
		else
			explicitTexture = device->CreateTexture(explicitDesc);
		NLS_ASSERT(explicitTexture != nullptr, "FrameGraphTexture failed to create explicit texture.");
		ownsResource = true;
		executionContext->RegisterTransientTexture(
			explicitTexture,
			GetFullSubresourceRange(explicitTexture),
			GetTransientRetireFrameIndex(*executionContext));

		NLS::Render::RHITextureViewDesc viewDesc;
		viewDesc.format = explicitTexture->GetDesc().format;
		viewDesc.debugName = !desc.debugName.empty()
			? desc.debugName + "View"
			: "FrameGraphTextureView";
		explicitView = device->CreateTextureView(explicitTexture, viewDesc);
		executionContext->RegisterTransientTextureView(
			explicitView,
			GetTransientRetireFrameIndex(*executionContext));
	}

	void FrameGraphTexture::destroy(const Desc& desc, void* allocator)
	{
		(void)desc;
		auto* executionContext = static_cast<FrameGraphExecutionContext*>(allocator);
		NLS_ASSERT(executionContext != nullptr, "FrameGraphTexture requires a valid frame graph execution context");
		if (explicitTexture == nullptr && explicitView == nullptr)
			return;

		// The view is per-graph and never pooled; only the texture object is.
		explicitView.reset();
		const auto retirementFence = executionContext->GetFrameRetirementFence();
		if (pooledTransient && explicitTexture != nullptr &&
			retirementFence != nullptr &&
			executionContext->CanPoolTransientResources())
		{
			// FrameGraph's own end-of-pass destroy is a logical retirement, not
			// proof that the GPU finished. Hand the object to the pool with the
			// frame's retirement fence so it stays PendingRetirement until then.
			// With no fence there is no proof point, so the object is destroyed
			// normally instead of being aliased within the same frame.
			executionContext->transientPool->ReleaseTexture(
				*executionContext->device,
				explicitTexture,
				retirementFence);
		}
		explicitTexture.reset();
		ownsResource = false;
		pooledTransient = false;
	}

	void FrameGraphTexture::preRead(const Desc& desc, uint32_t flags, void* context)
	{
		auto* executionContext = static_cast<FrameGraphExecutionContext*>(context);
		NLS_ASSERT(executionContext != nullptr, "FrameGraphTexture requires a valid frame graph execution context");
		(void)flags;

		if (explicitTexture == nullptr || !executionContext->CanTrackExplicitResourceState())
			return;

		const auto targetState = GetExplicitTextureReadState(desc);
		NLS::Render::RHIBarrierDesc barrierDesc;
		barrierDesc.textureBarriers.push_back({
			explicitTexture,
			NLS::Render::ResourceState::Unknown,
			targetState.state,
			GetFullSubresourceRange(explicitTexture),
			NLS::Render::PipelineStageMask::AllCommands,
			targetState.stageMask,
			NLS::Render::AccessMask::MemoryRead | NLS::Render::AccessMask::MemoryWrite,
			targetState.accessMask
		});
		executionContext->RecordResourceBarriers(barrierDesc);
	}

	void FrameGraphTexture::preWrite(const Desc& desc, uint32_t, void* context)
	{
		auto* executionContext = static_cast<FrameGraphExecutionContext*>(context);
		NLS_ASSERT(executionContext != nullptr, "FrameGraphTexture requires a valid frame graph execution context");

		if (explicitTexture != nullptr && executionContext->CanTrackExplicitResourceState())
		{
			const auto targetState = GetExplicitTextureWriteState(desc);
			NLS::Render::RHIBarrierDesc barrierDesc;
			barrierDesc.textureBarriers.push_back({
				explicitTexture,
				NLS::Render::ResourceState::Unknown,
				targetState.state,
				GetFullSubresourceRange(explicitTexture),
				NLS::Render::PipelineStageMask::AllCommands,
				targetState.stageMask,
				NLS::Render::AccessMask::MemoryRead | NLS::Render::AccessMask::MemoryWrite,
				targetState.accessMask
			});
			executionContext->RecordResourceBarriers(barrierDesc);
		}
	}

	std::string FrameGraphTexture::toString(const Desc& desc)
	{
		return std::to_string(desc.extent.width) + "x" + std::to_string(desc.extent.height);
	}
}
