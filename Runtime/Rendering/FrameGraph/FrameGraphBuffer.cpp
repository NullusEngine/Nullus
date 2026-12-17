#include "Rendering/FrameGraph/FrameGraphBuffer.h"

#include <Debug/Assertion.h>

#include "Rendering/FrameGraph/FrameGraphExecutionContext.h"
#include "Rendering/FrameGraph/TransientResourcePool.h"

namespace NLS::Render
{
	namespace
	{
		struct ExplicitBufferState
		{
			NLS::Render::ResourceState state = NLS::Render::ResourceState::Unknown;
			NLS::Render::PipelineStageMask stageMask = NLS::Render::PipelineStageMask::AllCommands;
			NLS::Render::AccessMask accessMask = NLS::Render::AccessMask::MemoryRead;
		};

		NLS::Render::BufferUsageFlags ToExplicitBufferUsage(const FrameGraphBuffer::Desc& desc)
		{
			NLS::Render::BufferUsageFlags flags = NLS::Render::BufferUsageFlags::None;
			switch (desc.type)
			{
			case NLS::Render::BufferType::Vertex: flags = flags | NLS::Render::BufferUsageFlags::Vertex; break;
			case NLS::Render::BufferType::Index: flags = flags | NLS::Render::BufferUsageFlags::Index; break;
			case NLS::Render::BufferType::Uniform: flags = flags | NLS::Render::BufferUsageFlags::Uniform; break;
			case NLS::Render::BufferType::ShaderStorage:
			default:
				flags = flags | NLS::Render::BufferUsageFlags::Storage;
				break;
			}

			if (desc.type != NLS::Render::BufferType::Uniform &&
				desc.usage != NLS::Render::BufferUsage::StaticDraw)
			{
				flags = flags | NLS::Render::BufferUsageFlags::CopyDst;
			}

				return flags | desc.additionalUsage;
		}

		NLS::Render::MemoryUsage ToExplicitMemoryUsage(const FrameGraphBuffer::Desc& desc)
		{
			if (desc.type == NLS::Render::BufferType::Uniform)
				return NLS::Render::MemoryUsage::CPUToGPU;

			switch (desc.usage)
			{
			case NLS::Render::BufferUsage::DynamicDraw:
			case NLS::Render::BufferUsage::StreamDraw:
				return NLS::Render::MemoryUsage::GPUOnly;
			case NLS::Render::BufferUsage::StaticDraw:
			default:
				return NLS::Render::MemoryUsage::GPUOnly;
			}
		}

		NLS::Render::RHIBufferDesc ToExplicitBufferDesc(const FrameGraphBuffer::Desc& desc)
		{
			NLS::Render::RHIBufferDesc explicitDesc;
			explicitDesc.size = desc.size;
			explicitDesc.usage = ToExplicitBufferUsage(desc);
			explicitDesc.memoryUsage = ToExplicitMemoryUsage(desc);
			explicitDesc.debugName = !desc.debugName.empty()
				? desc.debugName
				: "FrameGraphBuffer";
			return explicitDesc;
		}

		ExplicitBufferState GetExplicitBufferReadState(const FrameGraphBuffer::Desc& desc)
		{
			switch (desc.type)
			{
			case NLS::Render::BufferType::Vertex:
				return {
					NLS::Render::ResourceState::VertexBuffer,
					NLS::Render::PipelineStageMask::VertexInput,
					NLS::Render::AccessMask::VertexRead
				};
			case NLS::Render::BufferType::Index:
				return {
					NLS::Render::ResourceState::IndexBuffer,
					NLS::Render::PipelineStageMask::VertexInput,
					NLS::Render::AccessMask::IndexRead
				};
			case NLS::Render::BufferType::Uniform:
				return {
					NLS::Render::ResourceState::GenericRead,
					NLS::Render::PipelineStageMask::AllGraphics | NLS::Render::PipelineStageMask::ComputeShader,
					NLS::Render::AccessMask::UniformRead
				};
			case NLS::Render::BufferType::ShaderStorage:
			default:
				return {
					NLS::Render::ResourceState::ShaderRead,
					NLS::Render::PipelineStageMask::AllGraphics | NLS::Render::PipelineStageMask::ComputeShader,
					NLS::Render::AccessMask::ShaderRead
				};
			}
		}

		ExplicitBufferState GetExplicitBufferWriteState(const FrameGraphBuffer::Desc& desc)
		{
			if (desc.type == NLS::Render::BufferType::ShaderStorage)
			{
				return {
					NLS::Render::ResourceState::ShaderWrite,
					NLS::Render::PipelineStageMask::AllGraphics | NLS::Render::PipelineStageMask::ComputeShader,
					NLS::Render::AccessMask::ShaderWrite
				};
			}

			return GetExplicitBufferReadState(desc);
		}
	}

	void FrameGraphBuffer::create(const Desc& desc, void* allocator)
	{
		auto* executionContext = static_cast<FrameGraphExecutionContext*>(allocator);
		NLS_ASSERT(executionContext != nullptr, "FrameGraphBuffer requires a valid frame graph execution context");
		auto* device = executionContext->device;
		NLS_ASSERT(device != nullptr, "FrameGraphBuffer requires an explicit RHIDevice in formal-only mode.");

		if (explicitBuffer != nullptr)
			return;

		// Only fence-proven idle objects may be reused.
		if (executionContext->CanPoolTransientResources())
			executionContext->transientPool->CollectCompleted();

		const auto explicitDesc = ToExplicitBufferDesc(desc);
		pooledTransient = executionContext->CanPoolTransientResources();
		if (pooledTransient)
			explicitBuffer = executionContext->transientPool->AcquireBuffer(*device, explicitDesc);
		else
			explicitBuffer = device->CreateBuffer(explicitDesc);
		NLS_ASSERT(explicitBuffer != nullptr, "FrameGraphBuffer failed to create explicit buffer.");
		ownsResource = true;
		executionContext->RegisterTransientBuffer(
			explicitBuffer,
			executionContext->frameContext != nullptr
				? executionContext->frameContext->frameIndex
				: 0u);
	}

	void FrameGraphBuffer::destroy(const Desc&, void* allocator)
	{
		auto* executionContext = static_cast<FrameGraphExecutionContext*>(allocator);
		NLS_ASSERT(executionContext != nullptr, "FrameGraphBuffer requires a valid frame graph execution context");
		if (explicitBuffer == nullptr)
			return;

		const auto retirementFence = executionContext->GetFrameRetirementFence();
		if (pooledTransient && explicitBuffer != nullptr &&
			retirementFence != nullptr &&
			executionContext->CanPoolTransientResources())
		{
			// Logical destruction only: the object stays PendingRetirement until
			// the frame's GPU fence signals. Without a fence it is destroyed
			// instead, so a same-frame pass can never alias it.
			executionContext->transientPool->ReleaseBuffer(
				*executionContext->device,
				explicitBuffer,
				retirementFence);
		}
		explicitBuffer.reset();
		ownsResource = false;
		pooledTransient = false;
	}

	void FrameGraphBuffer::preRead(const Desc& desc, uint32_t flags, void* context)
	{
		auto* executionContext = static_cast<FrameGraphExecutionContext*>(context);
		NLS_ASSERT(executionContext != nullptr, "FrameGraphBuffer requires a valid frame graph execution context");

		if (explicitBuffer == nullptr || !executionContext->CanTrackExplicitResourceState())
			return;

			const auto targetState = flags == kIndirectRead ? ExplicitBufferState{
				NLS::Render::ResourceState::IndirectArgument,NLS::Render::PipelineStageMask::DrawIndirect,
				NLS::Render::AccessMask::IndirectRead} : GetExplicitBufferReadState(desc);
		NLS::Render::RHIBarrierDesc barrierDesc;
		barrierDesc.bufferBarriers.push_back({
			explicitBuffer,
			NLS::Render::ResourceState::Unknown,
			targetState.state,
			NLS::Render::PipelineStageMask::AllCommands,
			targetState.stageMask,
			NLS::Render::AccessMask::MemoryRead | NLS::Render::AccessMask::MemoryWrite,
			targetState.accessMask
		});
		executionContext->RecordResourceBarriers(barrierDesc);
	}

	void FrameGraphBuffer::preWrite(const Desc& desc, uint32_t flags, void* context)
	{
		auto* executionContext = static_cast<FrameGraphExecutionContext*>(context);
		NLS_ASSERT(executionContext != nullptr, "FrameGraphBuffer requires a valid frame graph execution context");

		if (explicitBuffer != nullptr && executionContext->CanTrackExplicitResourceState())
		{
			const auto targetState = GetExplicitBufferWriteState(desc);
			NLS::Render::RHIBarrierDesc barrierDesc;
			barrierDesc.bufferBarriers.push_back({
				explicitBuffer,
				NLS::Render::ResourceState::Unknown,
				targetState.state,
				NLS::Render::PipelineStageMask::AllCommands,
				targetState.stageMask,
				NLS::Render::AccessMask::MemoryRead | NLS::Render::AccessMask::MemoryWrite,
				targetState.accessMask
			});
			executionContext->RecordResourceBarriers(barrierDesc);
			return;
		}

		preRead(desc, flags, context);
	}

	std::string FrameGraphBuffer::toString(const Desc& desc)
	{
		return std::to_string(desc.size) + " bytes";
	}
}
