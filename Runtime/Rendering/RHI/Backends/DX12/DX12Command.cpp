#include "Rendering/RHI/Backends/DX12/DX12Command.h"

#include "Profiling/Profiler.h"
#include "Rendering/Context/FrameDebugCapture.h"
#include "Rendering/RHI/Backends/DX12/DX12DebugNameUtils.h"
#include "Rendering/RHI/Backends/DX12/DX12FormatUtils.h"
#include "Rendering/RHI/Backends/DX12/DX12InfoQueueUtils.h"
#include "Rendering/RHI/Backends/DX12/DX12RenderPassUtils.h"
#include "Rendering/RHI/Backends/DX12/DX12Resource.h"
#include "Rendering/RHI/Backends/DX12/DX12TextureViewUtils.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <Debug/Logger.h>

#if defined(_WIN32)
#include <Windows.h>
#include <d3d12.h>
#endif

namespace NLS::Render
{
	namespace
	{
#if defined(_WIN32)
		std::wstring Utf8ToWideString(const std::string& value)
		{
			if (value.empty())
				return {};

			const int requiredChars = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
			if (requiredChars <= 1)
				return {};

			std::wstring wide(static_cast<size_t>(requiredChars), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, wide.data(), requiredChars);
			wide.resize(static_cast<size_t>(requiredChars - 1));
			return wide;
		}

		void SetDx12ObjectName(ID3D12Object* object, const std::string& debugName)
		{
			if (object == nullptr || debugName.empty())
				return;

			const std::wstring wideName = Utf8ToWideString(debugName);
			if (!wideName.empty())
				object->SetName(wideName.c_str());
		}

		constexpr UINT kPixEventAnsiVersion = 1u;

		void BeginDx12DebugEvent(ID3D12GraphicsCommandList* commandList, const std::string& label)
		{
			if (commandList == nullptr || label.empty())
				return;

			commandList->BeginEvent(
				kPixEventAnsiVersion,
				label.c_str(),
				static_cast<UINT>(label.size() + 1u));
		}

		void EndDx12DebugEvent(ID3D12GraphicsCommandList* commandList)
		{
			if (commandList == nullptr)
				return;

			commandList->EndEvent();
		}

		NLS::Render::ScopedDx12InfoQueueMessageFilter MakeBackbufferClearValueWarningFilter(
			ID3D12Device* device,
			const bool shouldFilter)
		{
			return NLS::Render::ScopedDx12InfoQueueMessageFilter(
				shouldFilter ? device : nullptr,
				D3D12_MESSAGE_ID_CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE);
		}

		void AppendDX12TextureTransitionBarriers(
			std::vector<D3D12_RESOURCE_BARRIER>& barriers,
			ID3D12Resource* resource,
			const NLS::Render::RHITextureDesc& textureDesc,
			const NLS::Render::RHISubresourceRange& subresourceRange,
			const D3D12_RESOURCE_STATES stateBefore,
			const D3D12_RESOURCE_STATES stateAfter)
		{
			if (resource == nullptr || stateBefore == stateAfter)
				return;

			D3D12_RESOURCE_BARRIER barrier{};
			barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barrier.Transition.pResource = resource;
			barrier.Transition.StateBefore = stateBefore;
			barrier.Transition.StateAfter = stateAfter;

			if (NLS::Render::DoesDX12BarrierRangeCoverWholeTexture(textureDesc, subresourceRange))
			{
				barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
				barriers.push_back(barrier);
				return;
			}

			const auto subresourceIndices =
				NLS::Render::BuildDX12BarrierSubresourceIndices(textureDesc, subresourceRange);
			for (const auto subresourceIndex : subresourceIndices)
			{
				barrier.Transition.Subresource = subresourceIndex;
				barriers.push_back(barrier);
			}
		}

		bool IsLegalCpuVisibleBufferState(
			const NLS::Render::RHIBuffer& buffer,
			const NLS::Render::ResourceState state)
		{
			const auto memoryUsage = buffer.GetDesc().memoryUsage;
			if (memoryUsage == NLS::Render::MemoryUsage::CPUToGPU)
				return state == NLS::Render::ResourceState::Unknown ||
					state == NLS::Render::ResourceState::GenericRead;
			if (memoryUsage == NLS::Render::MemoryUsage::GPUToCPU)
				return state == NLS::Render::ResourceState::Unknown ||
					state == NLS::Render::ResourceState::CopyDst;
			return true;
		}

		bool IsLegalCpuVisibleBufferTransition(
			const NLS::Render::RHIBuffer& buffer,
			const NLS::Render::ResourceState before,
			const NLS::Render::ResourceState after)
		{
			return IsLegalCpuVisibleBufferState(buffer, before) &&
				IsLegalCpuVisibleBufferState(buffer, after);
		}

		bool IsD3D12CommonPromotionAllowedForTexture(const NLS::Render::ResourceState state)
		{
			constexpr uint32_t promotableStates =
				static_cast<uint32_t>(NLS::Render::ResourceState::CopySrc) |
				static_cast<uint32_t>(NLS::Render::ResourceState::CopyDst) |
				static_cast<uint32_t>(NLS::Render::ResourceState::ShaderRead);
			const auto stateMask = static_cast<uint32_t>(state);
			return stateMask != 0u && (stateMask & ~promotableStates) == 0u;
		}

		bool ShouldFilterUnresolvedPartialTextureBarrier(
			const NLS::Render::RHITexture& texture,
			const NLS::Render::RHITextureBarrier& barrier)
		{
			const bool coversWholeTexture =
				NLS::Render::DoesDX12BarrierRangeCoverWholeTexture(
					texture.GetDesc(),
					barrier.subresourceRange);
			return barrier.before == NLS::Render::ResourceState::Unknown &&
				!coversWholeTexture &&
				IsD3D12CommonPromotionAllowedForTexture(barrier.after);
		}

		bool IsValidDX12BufferCopyEndpoint(
			const NLS::Render::RHIBuffer& source,
			const NLS::Render::RHIBuffer& destination,
			const std::string& debugName)
		{
			const auto sourceMemory = source.GetDesc().memoryUsage;
			const auto destinationMemory = destination.GetDesc().memoryUsage;
			if (destinationMemory == NLS::Render::MemoryUsage::CPUToGPU)
			{
				NLS_LOG_ERROR("NativeDX12CommandBuffer::CopyBuffer rejected CPUToGPU destination: " + debugName);
				return false;
			}
			if (sourceMemory == NLS::Render::MemoryUsage::GPUToCPU)
			{
				NLS_LOG_ERROR("NativeDX12CommandBuffer::CopyBuffer rejected GPUToCPU source: " + debugName);
				return false;
			}
			return true;
		}

		uint32_t MipDimension(uint32_t value, const uint32_t mipLevel)
		{
			value = (std::max)(value, 1u);
			for (uint32_t index = 0u; index < mipLevel; ++index)
				value = (std::max)(value / 2u, 1u);
			return value;
		}

		bool IsValidDX12BufferToTextureCopyDesc(
			const NLS::Render::RHIBufferToTextureCopyDesc& desc,
			const NLS::Render::RHIBufferDesc& sourceDesc,
			const NLS::Render::RHITextureDesc& destinationDesc)
		{
			const uint32_t mipLevels = (std::max)(destinationDesc.mipLevels, 1u);
			if (desc.mipLevel >= mipLevels)
			{
				NLS_LOG_ERROR("NativeDX12CommandBuffer::CopyBufferToTexture received an out-of-range mip level");
				return false;
			}

			const uint32_t layerCount = NLS::Render::GetTextureLayerCount(destinationDesc.dimension, destinationDesc.arrayLayers);
			if (desc.arrayLayer >= layerCount)
			{
				NLS_LOG_ERROR("NativeDX12CommandBuffer::CopyBufferToTexture received an out-of-range array layer");
				return false;
			}

            if (desc.extent.width == 0u || desc.extent.height == 0u || desc.extent.depth == 0u ||
                (destinationDesc.dimension != NLS::Render::TextureDimension::Texture3D && desc.extent.depth != 1u))
			{
				NLS_LOG_ERROR("NativeDX12CommandBuffer::CopyBufferToTexture requires a non-empty single-depth copy extent");
				return false;
			}

			const uint32_t mipWidth = MipDimension(destinationDesc.extent.width, desc.mipLevel);
			const uint32_t mipHeight = MipDimension(destinationDesc.extent.height, desc.mipLevel);
			if (desc.textureOffset.x >= mipWidth ||
				desc.textureOffset.y >= mipHeight ||
                desc.extent.width > mipWidth - desc.textureOffset.x ||
                desc.extent.height > mipHeight - desc.textureOffset.y ||
                desc.textureOffset.z >= (destinationDesc.dimension == NLS::Render::TextureDimension::Texture3D ? MipDimension(destinationDesc.extent.depth, desc.mipLevel) : 1u) ||
                desc.extent.depth > (destinationDesc.dimension == NLS::Render::TextureDimension::Texture3D ? MipDimension(destinationDesc.extent.depth, desc.mipLevel) : 1u) - desc.textureOffset.z)
			{
				NLS_LOG_ERROR("NativeDX12CommandBuffer::CopyBufferToTexture copy box is outside the destination mip bounds");
				return false;
			}

			const auto* descriptor = NLS::Render::GetTextureFormatDescriptor(destinationDesc.format);
			if (descriptor == nullptr || descriptor->blockWidth == 0u || descriptor->blockHeight == 0u)
				return false;

			if (descriptor->isCompressed)
			{
				const bool rightEdge = desc.textureOffset.x + desc.extent.width == mipWidth;
				const bool bottomEdge = desc.textureOffset.y + desc.extent.height == mipHeight;
				if ((desc.textureOffset.x % descriptor->blockWidth) != 0u ||
					(desc.textureOffset.y % descriptor->blockHeight) != 0u ||
					(!rightEdge && (desc.extent.width % descriptor->blockWidth) != 0u) ||
					(!bottomEdge && (desc.extent.height % descriptor->blockHeight) != 0u))
				{
					NLS_LOG_ERROR("NativeDX12CommandBuffer::CopyBufferToTexture compressed copy boxes must be block-aligned unless they reach the mip edge");
					return false;
				}
			}

			const uint32_t minimumRowPitch = NLS::Render::CalculateTextureRowPitch(destinationDesc.format, desc.extent.width);
			const uint32_t rowPitch = desc.rowPitch != 0u ? desc.rowPitch : minimumRowPitch;
			const uint32_t blockRows = (desc.extent.height + descriptor->blockHeight - 1u) / descriptor->blockHeight;
            const uint64_t slicePitch = desc.slicePitch ? desc.slicePitch : uint64_t(rowPitch) * blockRows;
            if (rowPitch < minimumRowPitch || slicePitch < uint64_t(rowPitch) * blockRows ||
                (desc.extent.depth > 1u && slicePitch % D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT != 0u))
                return false;
            const uint64_t requiredBytes = blockRows > 0u
                ? uint64_t(desc.extent.depth - 1u) * slicePitch + (static_cast<uint64_t>(blockRows - 1u) * rowPitch) + minimumRowPitch
				: 0u;
			if (requiredBytes == 0u ||
				desc.bufferOffset > sourceDesc.size ||
				requiredBytes > sourceDesc.size - desc.bufferOffset)
			{
				NLS_LOG_ERROR("NativeDX12CommandBuffer::CopyBufferToTexture source buffer span is smaller than the requested copy");
				return false;
			}

			return true;
		}

		IDX12BindingSetAccess* ResolveDX12BindingSetAccess(
			const std::shared_ptr<NLS::Render::RHIBindingSet>& bindingSet)
		{
			auto current = bindingSet;
			while (current != nullptr)
			{
				const auto nativeHandle = current->GetNativeBindingSetHandle();
				if (nativeHandle.backend == NLS::Render::BackendType::DX12 &&
					nativeHandle.handle != nullptr)
				{
					return static_cast<IDX12BindingSetAccess*>(nativeHandle.handle);
				}

				current = current->GetWrappedBindingSetShared();
			}
			return nullptr;
		}

		const char* ToDescriptorHeapKindName(const NLS::Render::DX12DescriptorHeapKind heapKind)
		{
			switch (heapKind)
			{
			case NLS::Render::DX12DescriptorHeapKind::Resource:
				return "Resource";
			case NLS::Render::DX12DescriptorHeapKind::Sampler:
				return "Sampler";
			}
			return "Unknown";
		}
#endif
	}

    NativeDX12CommandBuffer::NativeDX12CommandBuffer(
        ID3D12Device* device,
        ID3D12CommandQueue* queue,
#if defined(_WIN32)
        D3D12_COMMAND_LIST_TYPE commandListType,
        std::shared_ptr<ResolvedGpuQueueState> queueState,
#else
        int commandListType,
#endif
        const std::string& debugName)
        : m_debugName(debugName)
#if defined(_WIN32)
        , m_device(device)
        , m_queue(queue)
        , m_commandListType(commandListType)
        , m_isChildCommandBuffer(commandListType == D3D12_COMMAND_LIST_TYPE_BUNDLE)
        , m_resolvedQueueState(std::move(queueState))
#endif
	{
#if defined(_WIN32)
		if (device != nullptr)
		{
			const HRESULT allocatorHr = device->CreateCommandAllocator(m_commandListType, IID_PPV_ARGS(&m_allocator));
			if (FAILED(allocatorHr))
			{
				NLS_LOG_ERROR("NativeDX12CommandBuffer: CreateCommandAllocator failed hr=" + std::to_string(allocatorHr) + " name=" + m_debugName);
			}
			const HRESULT commandListHr = device->CreateCommandList(0, m_commandListType, m_allocator.Get(), nullptr, IID_PPV_ARGS(&m_commandList));
			if (FAILED(commandListHr))
			{
				NLS_LOG_ERROR("NativeDX12CommandBuffer: CreateCommandList failed hr=" + std::to_string(commandListHr) + " name=" + m_debugName);
			}
			SetDx12ObjectName(m_allocator.Get(), m_debugName + "_Allocator");
			SetDx12ObjectName(m_commandList.Get(), m_debugName);
			if (m_commandList != nullptr)
				m_commandList->Close();
		}
#else
		(void)device;
		(void)queue;
		(void)commandListType;
#endif
	}

	NativeDX12CommandBuffer::~NativeDX12CommandBuffer() = default;

	std::string_view NativeDX12CommandBuffer::GetDebugName() const
	{
		return m_debugName;
	}

	void NativeDX12CommandBuffer::EndPendingGpuProfileScopes()
	{
#if defined(_WIN32)
        const auto& resolvedState = m_resolvedQueueState;
        while (!m_debugEventScopeStack.empty())
        {
			EndDx12DebugEvent(m_commandList.Get());
			m_debugEventScopeStack.pop_back();
		}

		while (!m_gpuProfileScopeStack.empty())
		{
			auto record = std::move(m_gpuProfileScopeStack.back());
			m_gpuProfileScopeStack.pop_back();
			if (record.beginQueryIndex != UINT32_MAX && resolvedState != nullptr && resolvedState->timestampHeap != nullptr && m_commandList != nullptr)
			{
				m_commandList->EndQuery(resolvedState->timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, record.endQueryIndex);
				m_pendingResolvedGpuSpans.push_back({record.event.name, record.event.threadName,
					record.event.depth, record.beginQueryIndex, record.endQueryIndex});
			}
			NLS::Base::Profiler::EndGpuScope(record.event);
		}

		if (!m_pendingResolvedGpuSpans.empty() && resolvedState != nullptr)
		{
			ResolvedGpuBatch batch;
			batch.spans = std::move(m_pendingResolvedGpuSpans);
			m_pendingResolvedGpuSpans.clear();
			std::lock_guard lock(resolvedState->mutex);
			resolvedState->batches.push_back(std::move(batch));
		}
#endif
	}

	void NativeDX12CommandBuffer::ClearBoundPipelineState()
	{
		m_boundPipeline.reset();
		m_boundComputePipeline.reset();
		m_boundDescriptorTables.clear();
		m_boundPushConstantRootParameters.clear();
		m_descriptorTableBindingError.clear();
#if defined(_WIN32)
		m_plannedRootDescriptorTables.clear();
		m_bindingComputePipeline = false;
#endif
	}

#if defined(_WIN32)
	bool NativeDX12CommandBuffer::IsBoundGraphicsPipelineNativeValid() const
	{
		if (m_boundPipeline == nullptr)
			return false;

		const auto* nativePipeline = dynamic_cast<const IDX12GraphicsPipelineAccess*>(m_boundPipeline.get());
		return nativePipeline != nullptr &&
			nativePipeline->GetRootSignature() != nullptr &&
			nativePipeline->GetPipelineState() != nullptr;
	}

	bool NativeDX12CommandBuffer::IsBoundComputePipelineNativeValid() const
	{
		if (m_boundComputePipeline == nullptr)
			return false;

		const auto* nativePipeline = dynamic_cast<const IDX12ComputePipelineAccess*>(m_boundComputePipeline.get());
		return nativePipeline != nullptr &&
			nativePipeline->GetRootSignature() != nullptr &&
			nativePipeline->GetPipelineState() != nullptr;
	}

	bool NativeDX12CommandBuffer::HasInitializedRequiredRootDescriptorTables(std::string_view operationName) const
	{
		bool allRequiredTablesInitialized = true;
		for (size_t rootParameterIndex = 0; rootParameterIndex < m_boundDescriptorTables.size(); ++rootParameterIndex)
		{
            if (rootParameterIndex < m_plannedRootDescriptorTables.size() && m_plannedRootDescriptorTables[rootParameterIndex].applied)
            {
				continue;
			}

			allRequiredTablesInitialized = false;
			const auto& table = m_boundDescriptorTables[rootParameterIndex];
			NLS_LOG_ERROR(
				"NativeDX12CommandBuffer::" + std::string(operationName) +
				" missing root descriptor table: commandList=" + m_debugName +
				" rootIndex=" + std::to_string(rootParameterIndex) +
				" set=" + std::to_string(table.set) +
				" heap=" + ToDescriptorHeapKindName(table.heapKind));
		}
		return allRequiredTablesInitialized;
	}

	bool NativeDX12CommandBuffer::ValidateDescriptorTableBindings(std::string_view operationName) const
	{
		if (!m_descriptorTableBindingError.empty())
		{
			NLS_LOG_ERROR(
				"NativeDX12CommandBuffer::" + std::string(operationName) +
				" descriptor table binding failed earlier: commandList=" + m_debugName +
				" reason=" + m_descriptorTableBindingError);
			return false;
		}
		return true;
	}

	void NativeDX12CommandBuffer::SetDescriptorTableBindingError(std::string message)
	{
		if (m_descriptorTableBindingError.empty())
			m_descriptorTableBindingError = std::move(message);
	}

	void NativeDX12CommandBuffer::ClearDescriptorTableBindingError()
	{
		m_descriptorTableBindingError.clear();
	}

	void NativeDX12CommandBuffer::RemoveBoundBindingSet(uint32_t setIndex)
	{
        for (size_t index = 0; index < m_boundDescriptorTables.size(); ++index)
        {
            if (m_boundDescriptorTables[index].set == setIndex)
                m_plannedRootDescriptorTables[index] = {};
        }
        m_descriptorTablesDirty = true;
    }

	bool NativeDX12CommandBuffer::FlushBoundDescriptorTables()
	{
        if (m_commandList == nullptr || m_boundDescriptorTables.empty())
            return true;
        if (!ValidateDescriptorTableBindings("FlushBoundDescriptorTables"))
            return false;

        ID3D12DescriptorHeap* desiredResourceHeap = nullptr;
        ID3D12DescriptorHeap* desiredSamplerHeap = nullptr;
        for (size_t index = 0; index < m_boundDescriptorTables.size(); ++index)
        {
            const auto& table = m_boundDescriptorTables[index];
            const auto& planned = m_plannedRootDescriptorTables[index];
            if (planned.heap == nullptr)
            {
                SetDescriptorTableBindingError(
                    "root descriptor table " + std::to_string(index) + " requires set " + std::to_string(table.set) + " heap " + ToDescriptorHeapKindName(table.heapKind) + ", but no binding set was bound");
                continue;
            }
            auto*& desiredHeap = table.heapKind == NLS::Render::DX12DescriptorHeapKind::Sampler ? desiredSamplerHeap : desiredResourceHeap;
            if (desiredHeap != nullptr && desiredHeap != planned.heap)
            {
                SetDescriptorTableBindingError(
                    "root descriptor tables reference multiple DX12 shader-visible " + std::string(ToDescriptorHeapKindName(table.heapKind)) + " heaps in one command list");
                continue;
            }
            desiredHeap = planned.heap;
        }
        if (!ValidateDescriptorTableBindings("FlushBoundDescriptorTables"))
            return false;

        const bool heapsChanged = !m_descriptorHeapsSet || desiredResourceHeap != m_currentResourceDescriptorHeap || desiredSamplerHeap != m_currentSamplerDescriptorHeap;
        if (m_isChildCommandBuffer && m_descriptorHeapsSet && heapsChanged)
        {
            NLS_LOG_ERROR("NativeDX12CommandBuffer::FlushBoundDescriptorTables rejected descriptor heap change inside child bundle: " + m_debugName);
            m_childRecordingValid = false;
            return false;
        }

        if (heapsChanged)
        {
            ID3D12DescriptorHeap* activeHeaps[2] = {};
            UINT heapCount = 0;
            if (desiredResourceHeap != nullptr)
                activeHeaps[heapCount++] = desiredResourceHeap;
            if (desiredSamplerHeap != nullptr)
                activeHeaps[heapCount++] = desiredSamplerHeap;
            m_commandList->SetDescriptorHeaps(heapCount, activeHeaps);
            m_currentResourceDescriptorHeap = desiredResourceHeap;
            m_currentSamplerDescriptorHeap = desiredSamplerHeap;
            m_descriptorHeapsSet = true;
        }
        for (UINT index = 0; index < m_plannedRootDescriptorTables.size(); ++index)
        {
            auto& planned = m_plannedRootDescriptorTables[index];
            if (!heapsChanged && planned.applied)
                continue;
            if (m_bindingComputePipeline)
                m_commandList->SetComputeRootDescriptorTable(index, planned.gpuHandle);
            else
                m_commandList->SetGraphicsRootDescriptorTable(index, planned.gpuHandle);
            planned.applied = true;
        }
        return true;
    }

	bool NativeDX12CommandBuffer::FlushBoundDescriptorTablesIfDirty()
	{
		if (!m_descriptorTablesDirty)
			return true;

		if (!FlushBoundDescriptorTables())
			return false;

		m_descriptorTablesDirty = false;
		return true;
	}

	void NativeDX12CommandBuffer::InvalidateParentStateAfterChildExecution()
	{
		m_boundPipeline.reset();
		m_boundComputePipeline.reset();
		m_boundDescriptorTables.clear();
		m_boundPushConstantRootParameters.clear();
		m_descriptorTableBindingError.clear();
		m_plannedRootDescriptorTables.clear();
		m_descriptorTablesDirty = false;
		m_bindingComputePipeline = false;
	}
#endif

	void NativeDX12CommandBuffer::Begin()
	{
#if defined(_WIN32)
		if (m_recording)
			EndPendingGpuProfileScopes();
		m_hasClosedRecording = false;

		if (m_allocator == nullptr || m_commandList == nullptr)
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::Begin failed: allocator or command list is null name=" + m_debugName);
			return;
		}

		if (m_allocator != nullptr && m_commandList != nullptr)
		{
			const HRESULT allocatorHr = m_allocator->Reset();
			if (FAILED(allocatorHr))
			{
				NLS_LOG_ERROR("NativeDX12CommandBuffer::Begin failed: allocator reset hr=" + std::to_string(allocatorHr) + " name=" + m_debugName);
				return;
			}
			const HRESULT commandListHr = m_commandList->Reset(m_allocator.Get(), nullptr);
			if (FAILED(commandListHr))
			{
				NLS_LOG_ERROR("NativeDX12CommandBuffer::Begin failed: command list reset hr=" + std::to_string(commandListHr) + " name=" + m_debugName);
				return;
			}
			m_currentResourceDescriptorHeap = nullptr;
			m_currentSamplerDescriptorHeap = nullptr;
			m_boundDescriptorTables.clear();
			m_boundPushConstantRootParameters.clear();
            m_plannedRootDescriptorTables.clear();
            m_recordedTextureViewKeepAlive.clear();
			m_recordedBindingSetKeepAlive.clear();
			m_recordedPipelineKeepAlive.clear();
			m_recordedComputePipelineKeepAlive.clear();
			m_recordedBufferKeepAlive.clear();
        m_recordedTextureKeepAlive.clear();
        m_recordedQueryKeepAlive.clear();
			m_indexBufferBound = false;
			m_partialTextureStateDirty.clear();
			m_descriptorHeapsSet = false;
			m_descriptorTablesDirty = false;
			EndPendingGpuProfileScopes();
			m_bindingComputePipeline = false;
			m_recording = true;
			m_hasClosedRecording = false;
			m_childRecordingValid = true;
			NLS::Render::FrameDebugCaptureStore::Instance().BeginFrameCapture(m_commandList.Get());
		}
#endif
	}

	void NativeDX12CommandBuffer::End()
	{
#if defined(_WIN32)
		if (m_commandList != nullptr)
		{
			EndPendingGpuProfileScopes();
			NLS::Render::FrameDebugCaptureStore::Instance().EndFrameCapture(m_commandList.Get());
			const HRESULT closeHr = m_commandList->Close();
			m_recording = false;
			m_hasClosedRecording = SUCCEEDED(closeHr);
			if (FAILED(closeHr))
			{
				NLS_LOG_ERROR("NativeDX12CommandBuffer::End failed: command list close hr=" + std::to_string(closeHr) + " name=" + m_debugName);
			}
		}
#endif
	}

		void NativeDX12CommandBuffer::Reset()
		{
#if defined(_WIN32)
			NLS::Render::FrameDebugCaptureStore::Instance().DiscardCapture(m_commandList.Get());
			NLS_PROFILE_NAMED_SCOPE("NativeDX12CommandBuffer::Reset");
			{
				NLS_PROFILE_NAMED_SCOPE("DX12CommandReset::GpuProfileScopes");
				EndPendingGpuProfileScopes();
			}
			{
				NLS_PROFILE_NAMED_SCOPE("DX12CommandReset::RenderPassState");
				m_hasClosedRecording = false;
				m_childRecordingValid = true;
				m_activeRenderPassTransitions.clear();
				m_partialTextureStateDirty.clear();
			}
			{
				NLS_PROFILE_NAMED_SCOPE("DX12CommandReset::DescriptorState");
				m_currentResourceDescriptorHeap = nullptr;
				m_currentSamplerDescriptorHeap = nullptr;
				m_descriptorHeapsSet = false;
				m_descriptorTablesDirty = false;
				m_boundDescriptorTables.clear();
				m_boundPushConstantRootParameters.clear();
                m_plannedRootDescriptorTables.clear();
            }
			{
				NLS_PROFILE_NAMED_SCOPE("DX12CommandReset::TextureViewKeepAlive");
				m_recordedTextureViewKeepAlive.clear();
			}
			{
				NLS_PROFILE_NAMED_SCOPE("DX12CommandReset::BindingSetKeepAlive");
				m_recordedBindingSetKeepAlive.clear();
			}
			{
				NLS_PROFILE_NAMED_SCOPE("DX12CommandReset::PipelineKeepAlive");
				m_recordedPipelineKeepAlive.clear();
				m_recordedComputePipelineKeepAlive.clear();
			}
			{
				NLS_PROFILE_NAMED_SCOPE("DX12CommandReset::BufferKeepAlive");
				m_recordedBufferKeepAlive.clear();
                m_recordedTextureKeepAlive.clear();
                m_recordedQueryKeepAlive.clear();
				m_indexBufferBound = false;
			}
			{
				NLS_PROFILE_NAMED_SCOPE("DX12CommandReset::BoundPipelineState");
				m_bindingComputePipeline = false;
				m_boundPipeline.reset();
				m_boundComputePipeline.reset();
			}

			m_recording = false;
#endif
	}

	void NativeDX12CommandBuffer::ResetAndReleaseReferences()
	{
		if (m_recording)
			End();
		Reset();

#if defined(_WIN32)
		if (m_commandList == nullptr || m_allocator == nullptr)
			return;

		// Discard the native recording as well as the wrapper's keep-alive state
		// before DXGI ResizeBuffers releases the old backbuffers.
		const HRESULT resetHr = m_commandList->Reset(m_allocator.Get(), nullptr);
		if (FAILED(resetHr))
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::ResetAndReleaseReferences: command list reset hr=" +
				std::to_string(resetHr) + " name=" + m_debugName);
			return;
		}

		const HRESULT closeHr = m_commandList->Close();
		if (FAILED(closeHr))
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::ResetAndReleaseReferences: command list close hr=" +
				std::to_string(closeHr) + " name=" + m_debugName);
		}
#endif
	}

	bool NativeDX12CommandBuffer::IsRecording() const
	{
		return m_recording;
	}

	NLS::Render::NativeHandle NativeDX12CommandBuffer::GetNativeCommandBuffer() const
	{
#if defined(_WIN32)
		return { NLS::Render::BackendType::DX12, m_commandList.Get() };
#else
		return {};
#endif
	}

	bool NativeDX12CommandBuffer::EnsureResolvedGpuState(ResolvedGpuQueueState& state)
	{
#if defined(_WIN32)
		if (state.timestampHeap != nullptr)
			return state.timestampFrequency > 0u;
		if (state.failed || m_device == nullptr || m_queue == nullptr)
			return false;

		D3D12_QUERY_HEAP_DESC heapDesc{};
		heapDesc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
		heapDesc.Count = 2048u;
		if (FAILED(m_device->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&state.timestampHeap))))
		{
			NLS_LOG_WARNING("NativeDX12CommandBuffer: timestamp query heap creation failed name=" + m_debugName);
			state.failed = true;
			return false;
		}
		if (FAILED(m_queue->GetTimestampFrequency(&state.timestampFrequency)) || state.timestampFrequency == 0u)
		{
			NLS_LOG_WARNING("NativeDX12CommandBuffer: timestamp frequency unavailable name=" + m_debugName);
			state.timestampHeap.Reset();
			state.failed = true;
			return false;
		}

		D3D12_RESOURCE_DESC readbackDesc{};
		readbackDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		readbackDesc.Width = 2048u * sizeof(uint64_t);
		readbackDesc.Height = 1u;
		readbackDesc.DepthOrArraySize = 1u;
		readbackDesc.MipLevels = 1u;
		readbackDesc.Format = DXGI_FORMAT_UNKNOWN;
		readbackDesc.SampleDesc.Count = 1u;
		readbackDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

		D3D12_HEAP_PROPERTIES readbackProps{};
		readbackProps.Type = D3D12_HEAP_TYPE_READBACK;
		if (FAILED(m_device->CreateCommittedResource(&readbackProps, D3D12_HEAP_FLAG_NONE, &readbackDesc,
				D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&state.readbackBuffer))) ||
			FAILED(m_device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&state.fence))) ||
			FAILED(state.readbackBuffer->Map(0u, nullptr, &state.readbackMapped)))
		{
			NLS_LOG_WARNING("NativeDX12CommandBuffer: timestamp readback/fence creation failed name=" + m_debugName);
			state.timestampHeap.Reset();
			state.readbackBuffer.Reset();
			state.fence.Reset();
			state.readbackMapped = nullptr;
			state.failed = true;
			return false;
		}
		SetDx12ObjectName(state.timestampHeap.Get(), m_debugName + "_TimestampHeap");
		SetDx12ObjectName(state.readbackBuffer.Get(), m_debugName + "_TimestampReadback");
		return true;
#else
		return false;
#endif
	}

	void NativeDX12CommandBuffer::PumpResolvedGpuSpans(ResolvedGpuQueueState& state)
	{
#if defined(_WIN32)
		std::lock_guard lock(state.mutex);
		if (state.timestampHeap == nullptr || state.readbackMapped == nullptr ||
			state.fence == nullptr || state.timestampFrequency == 0u)
			return;

		// Read the oldest batch once its fence completed. The fence is signalled
		// during the recording pass AFTER the submission containing this batch's
		// ResolveQueryData, so queue FIFO order guarantees completion implies
		// the resolve has executed.
		if (!state.batches.empty())
		{
			auto& front = state.batches.front();
			if (front.resolveRecorded && front.signalIssued &&
				state.fence->GetCompletedValue() >= front.fenceValue)
			{
				struct TickPair
				{
					PendingResolvedGpuSpan span;
					uint64_t beginTick = 0u;
					uint64_t endTick = 0u;
				};
				std::vector<TickPair> resolved;
				resolved.reserve(front.spans.size());
				uint64_t batchBeginTick = UINT64_MAX;
				const auto* values = static_cast<const uint64_t*>(state.readbackMapped);
				for (const auto& pending : front.spans)
				{
					TickPair item;
					item.span = pending;
					item.beginTick = values[pending.beginQueryIndex];
					item.endTick = values[pending.endQueryIndex];
					if (item.endTick < item.beginTick)
						item.endTick = item.beginTick;
					batchBeginTick = (std::min)(batchBeginTick, item.beginTick);
					resolved.push_back(item);
				}
				// Convert GPU ticks onto the shared steady-clock timeline with a
				// fresh queue calibration (GPU tick <-> CPU QPC pair), so resolved
				// spans line up with CPU scopes in the same trace.
				uint64_t calibrationGpuTick = 0u;
				uint64_t calibrationCpuQpc = 0u;
				const bool calibrated =
					SUCCEEDED(m_queue->GetClockCalibration(&calibrationGpuTick, &calibrationCpuQpc));
				LARGE_INTEGER qpcFrequency{};
				QueryPerformanceFrequency(&qpcFrequency);
				const auto toSteadyMicroseconds = [&](const uint64_t tick) -> int64_t {
					if (!calibrated || qpcFrequency.QuadPart <= 0)
						return static_cast<int64_t>((tick - batchBeginTick) * 1000000ull / state.timestampFrequency);
					const uint64_t qpcFrequencyValue = static_cast<uint64_t>(qpcFrequency.QuadPart);
					const int64_t calibrationBaseUs =
						static_cast<int64_t>(calibrationCpuQpc / qpcFrequencyValue) * 1000000 +
						static_cast<int64_t>((calibrationCpuQpc % qpcFrequencyValue) * 1000000ull / qpcFrequencyValue);
					const int64_t deltaTicks =
						static_cast<int64_t>(tick) - static_cast<int64_t>(calibrationGpuTick);
					return calibrationBaseUs +
						static_cast<int64_t>(deltaTicks * 1000000ll / static_cast<int64_t>(state.timestampFrequency));
				};

				for (const auto& item : resolved)
				{
					state.inFlightTimestampQueries.erase(item.span.beginQueryIndex);
					state.inFlightTimestampQueries.erase(item.span.endQueryIndex);
					NLS::Base::ProfilerResolvedGpuSpan span;
					span.name = item.span.name;
					span.threadName = item.span.threadName;
					span.depth = item.span.depth;
					span.startUs = toSteadyMicroseconds(item.beginTick);
					span.endUs = toSteadyMicroseconds(item.endTick);
					if (span.endUs < span.startUs)
						span.endUs = span.startUs;
					NLS::Base::Profiler::SubmitResolvedGpuSpan(std::move(span));
				}
				state.batches.pop_front();
			}
		}

		// Advance the oldest batch one stage: record its resolution into the
		// readback buffer (executing with the current submission), or, on the
		// following pass, signal the fence behind that submission.
		if (!state.batches.empty() && m_queue != nullptr)
		{
			auto& next = state.batches.front();
			if (next.resolveRecorded && !next.signalIssued)
			{
				next.fenceValue = ++state.fenceCounter;
				m_queue->Signal(state.fence.Get(), next.fenceValue);
				next.signalIssued = true;
			}
			else if (!next.resolveRecorded && m_commandList != nullptr)
			{
				for (const auto& pending : next.spans)
				{
					m_commandList->ResolveQueryData(state.timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
						pending.beginQueryIndex, 2u, state.readbackBuffer.Get(),
						static_cast<UINT64>(pending.beginQueryIndex) * sizeof(uint64_t));
				}
				next.resolveRecorded = true;
			}
		}
#endif
	}

	void NativeDX12CommandBuffer::BeginGpuProfileScope(
		const std::string_view name,
		const std::string_view sourceFunction)
	{
#if defined(_WIN32)
		const auto debugLabel = NLS::Render::BuildDX12GpuScopeDebugLabel(name, sourceFunction);
		BeginDx12DebugEvent(m_commandList.Get(), debugLabel);
		m_debugEventScopeStack.push_back({ DebugEventScopeKind::GpuProfile, debugLabel });

        // Bundles support debug markers, but neither timestamp queries nor ResolveQueryData.
        if (m_isChildCommandBuffer)
            return;

        const auto& resolvedState = m_resolvedQueueState;
        if (resolvedState != nullptr)
            PumpResolvedGpuSpans(*resolvedState);
        uint32_t beginQueryIndex = UINT32_MAX;
        uint32_t endQueryIndex = UINT32_MAX;
        if (resolvedState != nullptr && m_commandList != nullptr && NLS::Base::Profiler::IsEnabled())
        {
            auto& state = *resolvedState;
            std::lock_guard lock(state.mutex);
            const uint32_t candidateBegin = state.nextTimestampQueryIndex;
            const uint32_t candidateEnd = candidateBegin + 1u;
            if (EnsureResolvedGpuState(state) && !state.inFlightTimestampQueries.contains(candidateBegin) && !state.inFlightTimestampQueries.contains(candidateEnd))
            {
                beginQueryIndex = candidateBegin;
                endQueryIndex = candidateEnd;
                state.nextTimestampQueryIndex = (candidateEnd + 1u) % 2048u;
                state.inFlightTimestampQueries.insert(beginQueryIndex);
                state.inFlightTimestampQueries.insert(endQueryIndex);
                m_commandList->EndQuery(state.timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, beginQueryIndex);
            }
        }

        auto event = NLS::Base::Profiler::BeginGpuScope(
            m_commandList.Get(),
            m_queue,
            name,
            sourceFunction);
        if (event.active)
            m_gpuProfileScopeStack.push_back({std::move(event), beginQueryIndex, endQueryIndex});
        else if (beginQueryIndex != UINT32_MAX && resolvedState != nullptr)
        {
            // No destination took the scope event; still complete the query
            // pair so the ring indices stay balanced, and let resolution
            // dispatch decide delivery by capability.
            m_commandList->EndQuery(resolvedState->timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, endQueryIndex);
			m_pendingResolvedGpuSpans.push_back(
				{std::string(name), "Render Thread", 0u, beginQueryIndex, endQueryIndex});
        }
#else
		(void)name;
		(void)sourceFunction;
#endif
	}

	void NativeDX12CommandBuffer::EndGpuProfileScope()
	{
#if defined(_WIN32)
		auto resolvedState = m_resolvedQueueState;
		if (!m_gpuProfileScopeStack.empty())
		{
			auto record = std::move(m_gpuProfileScopeStack.back());
			m_gpuProfileScopeStack.pop_back();
			if (record.beginQueryIndex != UINT32_MAX && resolvedState != nullptr && resolvedState->timestampHeap != nullptr && m_commandList != nullptr)
			{
				m_commandList->EndQuery(resolvedState->timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, record.endQueryIndex);
				m_pendingResolvedGpuSpans.push_back({record.event.name, record.event.threadName,
					record.event.depth, record.beginQueryIndex, record.endQueryIndex});
			}
			NLS::Base::Profiler::EndGpuScope(record.event);
		}

		if (!m_debugEventScopeStack.empty())
		{
			auto& scope = m_debugEventScopeStack.back();
			if (scope.kind == DebugEventScopeKind::GpuProfile)
			{
				EndDx12DebugEvent(m_commandList.Get());
				m_debugEventScopeStack.pop_back();
			}
		}
#endif
	}

	void NativeDX12CommandBuffer::BeginRenderPass(const NLS::Render::RHIRenderPassDesc& desc)
	{
#if defined(_WIN32)
		if (m_isChildCommandBuffer)
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::BeginRenderPass rejected on child command buffer: " + m_debugName);
			m_childRecordingValid = false;
			return;
		}
		if (m_commandList == nullptr)
			return;

        if (NLS::Render::FrameDebugCaptureStore::Instance().IsCapturing())
        {
            m_currentPassDebugName = desc.debugName;
            NLS::Render::FrameDebugEvent passEvent;
            passEvent.type = NLS::Render::FrameDebugEventType::BeginRenderPass;
            passEvent.name = desc.debugName;
            if (!desc.colorAttachments.empty() && desc.colorAttachments[0].view != nullptr)
            {
                passEvent.renderTargetView = desc.colorAttachments[0].view;
                passEvent.renderTarget = desc.colorAttachments[0].view->GetTexture();
                if (passEvent.renderTarget != nullptr)
                {
                    passEvent.renderTargetName = passEvent.renderTarget->GetDesc().debugName;
                    passEvent.renderTargetWidth = passEvent.renderTarget->GetDesc().extent.width;
                    passEvent.renderTargetHeight = passEvent.renderTarget->GetDesc().extent.height;
                }
            }
            NLS::Render::FrameDebugCaptureStore::Instance().RecordEvent(std::move(passEvent));
        }

        const auto debugLabel = NLS::Render::BuildDX12GpuScopeDebugLabel(desc.debugName, "BeginRenderPass");
        BeginDx12DebugEvent(m_commandList.Get(), debugLabel);
		m_debugEventScopeStack.push_back({ DebugEventScopeKind::RenderPass, debugLabel });

		m_activeRenderPassTransitions.clear();
		const auto clearPlan = NLS::Render::BuildDX12RenderPassClearPlan(desc);
		const bool isBackbufferPass = desc.debugName == "BackbufferRenderPass";
		if (!desc.attachmentsRequireExternalStateTransitions)
		{
			std::vector<D3D12_RESOURCE_BARRIER> beginBarriers;
			for (const auto& colorAttachment : desc.colorAttachments)
			{
				if (colorAttachment.view == nullptr)
					continue;

				const auto& texture = colorAttachment.view->GetTexture();
				if (texture == nullptr)
					continue;

				const auto textureHandle = texture->GetNativeImageHandle();
				auto* resource = textureHandle.backend == NLS::Render::BackendType::DX12
					? static_cast<ID3D12Resource*>(textureHandle.handle)
					: nullptr;
				if (resource == nullptr)
					continue;

				D3D12_RESOURCE_STATES stateBefore = isBackbufferPass
					? D3D12_RESOURCE_STATE_PRESENT
					: ToD3D12ResourceState(texture->GetState());
				if (!isBackbufferPass && stateBefore == D3D12_RESOURCE_STATE_COMMON && texture->GetState() == NLS::Render::ResourceState::Unknown)
					stateBefore = D3D12_RESOURCE_STATE_COMMON;
				const D3D12_RESOURCE_STATES stateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
				const D3D12_RESOURCE_STATES stateAfterPass = isBackbufferPass
					? D3D12_RESOURCE_STATE_PRESENT
					: D3D12_RESOURCE_STATE_COMMON;
				const auto& subresourceRange = colorAttachment.view->GetDesc().subresourceRange;
				const bool coversWholeTexture =
					NLS::Render::DoesDX12BarrierRangeCoverWholeTexture(
						texture->GetDesc(),
						subresourceRange);

				AppendDX12TextureTransitionBarriers(
					beginBarriers,
					resource,
					texture->GetDesc(),
					subresourceRange,
					stateBefore,
					stateAfter);

				m_activeRenderPassTransitions.push_back({
					resource,
					stateAfter,
					stateAfterPass,
					texture.get(),
					isBackbufferPass
						? NLS::Render::ResourceState::Present
						: NLS::Render::ResourceState::Unknown,
					subresourceRange,
					coversWholeTexture
				});
				if (auto* nativeTexture = dynamic_cast<NativeDX12Texture*>(texture.get()))
				{
					if (coversWholeTexture)
						nativeTexture->SetState(NLS::Render::ResourceState::RenderTarget);
					else
					{
						nativeTexture->MarkPartialStateDirty();
						m_partialTextureStateDirty.insert(texture.get());
					}
				}
			}

			if (desc.depthStencilAttachment.has_value() && desc.depthStencilAttachment->view != nullptr)
			{
				const auto& texture = desc.depthStencilAttachment->view->GetTexture();
				if (texture != nullptr)
				{
					const auto textureHandle = texture->GetNativeImageHandle();
					auto* resource = textureHandle.backend == NLS::Render::BackendType::DX12
						? static_cast<ID3D12Resource*>(textureHandle.handle)
						: nullptr;
					if (resource != nullptr)
					{
						const D3D12_RESOURCE_STATES stateBefore = ToD3D12ResourceState(texture->GetState());
						const auto depthStencilState = desc.depthStencilAttachment->readOnlyDepthStencil
							? D3D12_RESOURCE_STATE_DEPTH_READ
							: D3D12_RESOURCE_STATE_DEPTH_WRITE;
						const auto textureState = desc.depthStencilAttachment->readOnlyDepthStencil
							? NLS::Render::ResourceState::DepthRead
							: NLS::Render::ResourceState::DepthWrite;
						const auto& subresourceRange = desc.depthStencilAttachment->view->GetDesc().subresourceRange;
						const bool coversWholeTexture =
							NLS::Render::DoesDX12BarrierRangeCoverWholeTexture(
								texture->GetDesc(),
								subresourceRange);
						AppendDX12TextureTransitionBarriers(
							beginBarriers,
							resource,
							texture->GetDesc(),
							subresourceRange,
							stateBefore,
							depthStencilState);

						m_activeRenderPassTransitions.push_back({
							resource,
							depthStencilState,
							D3D12_RESOURCE_STATE_COMMON,
							texture.get(),
							NLS::Render::ResourceState::Unknown,
							subresourceRange,
							coversWholeTexture
						});
						if (auto* nativeTexture = dynamic_cast<NativeDX12Texture*>(texture.get()))
						{
							if (coversWholeTexture)
								nativeTexture->SetState(textureState);
							else
							{
								nativeTexture->MarkPartialStateDirty();
								m_partialTextureStateDirty.insert(texture.get());
							}
						}
					}
				}
			}
			if (!beginBarriers.empty())
				m_commandList->ResourceBarrier(static_cast<UINT>(beginBarriers.size()), beginBarriers.data());
		}
		for (const auto& colorAttachment : desc.colorAttachments)
		{
			if (colorAttachment.view != nullptr)
				m_recordedTextureViewKeepAlive.push_back(colorAttachment.view);
		}
		if (desc.depthStencilAttachment.has_value() && desc.depthStencilAttachment->view != nullptr)
			m_recordedTextureViewKeepAlive.push_back(desc.depthStencilAttachment->view);

		std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> rtvHandles;
		rtvHandles.reserve(desc.colorAttachments.size());
		D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = {};
		std::vector<bool> hasRtvHandle;
		hasRtvHandle.reserve(desc.colorAttachments.size());
		bool hasDSV = false;

		for (const auto& colorAttachment : desc.colorAttachments)
		{
			D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle{};
			bool hasHandle = false;

			if (colorAttachment.view != nullptr)
			{
				NLS::Render::NativeHandle rtvHandleNative = colorAttachment.view->GetNativeRenderTargetView();
				void* rtv = rtvHandleNative.handle;
				if (rtv != nullptr)
				{
					rtvHandle.ptr = reinterpret_cast<UINT64>(rtv);
					hasHandle = true;
				}
			}

			rtvHandles.push_back(rtvHandle);
			hasRtvHandle.push_back(hasHandle);
		}

		if (desc.depthStencilAttachment.has_value() && desc.depthStencilAttachment->view != nullptr)
		{
			const auto access = desc.depthStencilAttachment->readOnlyDepthStencil
				? NLS::Render::RHIDepthStencilViewAccess::ReadOnlyDepthStencil
				: NLS::Render::RHIDepthStencilViewAccess::ReadWrite;
			NLS::Render::NativeHandle dsvHandleNative =
				desc.depthStencilAttachment->view->GetNativeDepthStencilView(access);
			void* dsv = dsvHandleNative.handle;
			if (dsv != nullptr)
			{
				dsvHandle.ptr = reinterpret_cast<UINT64>(dsv);
				hasDSV = true;
			}
		}

		D3D12_RECT fullRect{};
			fullRect.left = desc.renderArea.x;
			fullRect.top = desc.renderArea.y;
			fullRect.right = fullRect.left + (desc.renderArea.width > 0 ? desc.renderArea.width : 1920);
			fullRect.bottom = fullRect.top + (desc.renderArea.height > 0 ? desc.renderArea.height : 1080);
		m_commandList->RSSetScissorRects(1, &fullRect);

		std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> boundRtvHandles;
		boundRtvHandles.reserve(rtvHandles.size());
		for (size_t attachmentIndex = 0; attachmentIndex < rtvHandles.size(); ++attachmentIndex)
		{
			if (hasRtvHandle[attachmentIndex])
				boundRtvHandles.push_back(rtvHandles[attachmentIndex]);
		}

		if (!boundRtvHandles.empty() && hasDSV)
			m_commandList->OMSetRenderTargets(static_cast<UINT>(boundRtvHandles.size()), boundRtvHandles.data(), FALSE, &dsvHandle);
		else if (!boundRtvHandles.empty())
			m_commandList->OMSetRenderTargets(static_cast<UINT>(boundRtvHandles.size()), boundRtvHandles.data(), FALSE, nullptr);
        else
            m_commandList->OMSetRenderTargets(0,nullptr,FALSE,hasDSV?&dsvHandle:nullptr);

		for (const auto& clearRequest : clearPlan.colorClearRequests)
		{
			const uint32_t colorAttachmentIndex = clearRequest.attachmentIndex;
			if (colorAttachmentIndex >= rtvHandles.size() || !hasRtvHandle[colorAttachmentIndex])
				continue;

			const auto& clearValue = desc.colorAttachments[colorAttachmentIndex].clearValue;
			const FLOAT color[] = {
				clearValue.r,
				clearValue.g,
				clearValue.b,
				clearValue.a
			};
			const auto clearValueWarningFilter = MakeBackbufferClearValueWarningFilter(
				m_device,
				clearRequest.suppressClearValueMismatchWarning);
			const auto clearValueWarningScope = clearRequest.suppressClearValueMismatchWarning
				? std::unique_ptr<NLS::Render::ScopedDx12InfoQueueMessageScope>{}
				: std::make_unique<NLS::Render::ScopedDx12InfoQueueMessageScope>();
			m_commandList->ClearRenderTargetView(rtvHandles[colorAttachmentIndex], color, 1, &fullRect);
		}

		if (hasDSV && (clearPlan.clearDepth || clearPlan.clearStencil) && desc.depthStencilAttachment.has_value())
		{
			D3D12_CLEAR_FLAGS clearFlags = static_cast<D3D12_CLEAR_FLAGS>(0);
			if (clearPlan.clearDepth)
				clearFlags |= D3D12_CLEAR_FLAG_DEPTH;
			if (clearPlan.clearStencil)
				clearFlags |= D3D12_CLEAR_FLAG_STENCIL;

			const auto& clearValue = desc.depthStencilAttachment->clearValue;
			m_commandList->ClearDepthStencilView(
				dsvHandle,
				clearFlags,
				clearValue.depth,
				static_cast<UINT8>(clearValue.stencil),
				1,
				&fullRect);
		}
#else
		(void)desc;
#endif
	}

	void NativeDX12CommandBuffer::EndRenderPass()
	{
#if defined(_WIN32)
		if (m_isChildCommandBuffer)
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::EndRenderPass rejected on child command buffer: " + m_debugName);
			m_childRecordingValid = false;
			return;
		}
		if (m_commandList == nullptr)
			return;

        if (NLS::Render::FrameDebugCaptureStore::Instance().IsCapturing())
        {
            NLS::Render::FrameDebugEvent passEvent;
            passEvent.type = NLS::Render::FrameDebugEventType::EndRenderPass;
            passEvent.name = m_currentPassDebugName;
            NLS::Render::FrameDebugCaptureStore::Instance().RecordEvent(std::move(passEvent));
            m_currentPassDebugName.clear();
        }

        if (!m_activeRenderPassTransitions.empty())
        {
			std::vector<D3D12_RESOURCE_BARRIER> barriers;
			barriers.reserve(m_activeRenderPassTransitions.size());
			for (const auto& transition : m_activeRenderPassTransitions)
			{
				if (transition.resource == nullptr)
					continue;
				if (transition.stateAfterBegin == transition.stateAfterEnd)
					continue;

				if (transition.texture == nullptr)
					continue;

				AppendDX12TextureTransitionBarriers(
					barriers,
					transition.resource,
					transition.texture->GetDesc(),
					transition.subresourceRange,
					transition.stateAfterBegin,
					transition.stateAfterEnd);
			}

			if (!barriers.empty())
				m_commandList->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
			for (const auto& transition : m_activeRenderPassTransitions)
			{
				if (auto* nativeTexture = dynamic_cast<NativeDX12Texture*>(transition.texture))
				{
					if (transition.coversWholeTexture)
						nativeTexture->SetState(transition.textureStateAfterEnd);
					else
					{
						nativeTexture->MarkPartialStateDirty();
						m_partialTextureStateDirty.insert(transition.texture);
					}
				}
			}
			m_activeRenderPassTransitions.clear();
		}

		if (!m_debugEventScopeStack.empty())
		{
			auto& scope = m_debugEventScopeStack.back();
			if (scope.kind == DebugEventScopeKind::RenderPass)
			{
				EndDx12DebugEvent(m_commandList.Get());
				m_debugEventScopeStack.pop_back();
			}
		}
#endif
	}

	void NativeDX12CommandBuffer::SetViewport(const NLS::Render::RHIViewport& viewport)
	{
#if defined(_WIN32)
		if (m_isChildCommandBuffer)
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::SetViewport rejected on child command buffer: " + m_debugName);
			m_childRecordingValid = false;
			return;
		}
		if (m_commandList == nullptr)
			return;
		D3D12_VIEWPORT vp{};
		vp.Width = viewport.width;
		vp.Height = viewport.height;
		vp.MinDepth = viewport.minDepth;
		vp.MaxDepth = viewport.maxDepth;
        if (NLS::Render::FrameDebugCaptureStore::Instance().IsCapturing())
        {
            NLS::Render::FrameDebugEvent viewportEvent;
            viewportEvent.type = NLS::Render::FrameDebugEventType::SetViewport;
            viewportEvent.countA = static_cast<uint32_t>(viewport.width);
            viewportEvent.countB = static_cast<uint32_t>(viewport.height);
            NLS::Render::FrameDebugCaptureStore::Instance().RecordEvent(std::move(viewportEvent));
        }
        m_commandList->RSSetViewports(1, &vp);
#else
		(void)viewport;
#endif
	}

	void NativeDX12CommandBuffer::SetScissor(const NLS::Render::RHIRect2D& rect)
	{
#if defined(_WIN32)
		if (m_isChildCommandBuffer)
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::SetScissor rejected on child command buffer: " + m_debugName);
			m_childRecordingValid = false;
			return;
		}
		if (m_commandList == nullptr)
			return;
		D3D12_RECT scissor{};
		scissor.left = rect.x;
		scissor.top = rect.y;
		scissor.right = rect.x + rect.width;
		scissor.bottom = rect.y + rect.height;
        if (NLS::Render::FrameDebugCaptureStore::Instance().IsCapturing())
        {
            NLS::Render::FrameDebugEvent scissorEvent;
            scissorEvent.type = NLS::Render::FrameDebugEventType::SetScissor;
            scissorEvent.countA = rect.width;
            scissorEvent.countB = rect.height;
            NLS::Render::FrameDebugCaptureStore::Instance().RecordEvent(std::move(scissorEvent));
        }
        m_commandList->RSSetScissorRects(1, &scissor);
#else
		(void)rect;
#endif
	}

	void NativeDX12CommandBuffer::BindGraphicsPipeline(const std::shared_ptr<NLS::Render::RHIGraphicsPipeline>& pipeline)
	{
#if defined(_WIN32)
		if (m_commandList == nullptr || pipeline == nullptr)
			return;
		if (!m_bindingComputePipeline && m_boundPipeline == pipeline && IsBoundGraphicsPipelineNativeValid())
			return;

		auto* nativePipeline = dynamic_cast<IDX12GraphicsPipelineAccess*>(pipeline.get());
		if (nativePipeline == nullptr)
			return;

		ID3D12RootSignature* rootSig = nativePipeline->GetRootSignature();
		ID3D12PipelineState* pso = nativePipeline->GetPipelineState();
		if (rootSig == nullptr || pso == nullptr)
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::BindGraphicsPipeline rejected invalid native pipeline: " + std::string(pipeline->GetDebugName()));
			ClearBoundPipelineState();
			return;
		}

		m_commandList->SetGraphicsRootSignature(rootSig);
		m_commandList->SetPipelineState(pso);

		D3D12_PRIMITIVE_TOPOLOGY primitiveTopology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
		switch (pipeline->GetDesc().primitiveTopology)
		{
		case NLS::Render::PrimitiveTopology::PointList:
			primitiveTopology = D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
			break;
		case NLS::Render::PrimitiveTopology::LineList:
			primitiveTopology = D3D_PRIMITIVE_TOPOLOGY_LINELIST;
			break;
		case NLS::Render::PrimitiveTopology::TriangleList:
		default:
			primitiveTopology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
			break;
		}
		m_commandList->IASetPrimitiveTopology(primitiveTopology);
		if (pipeline->GetDesc().depthStencilState.stencilTest)
			m_commandList->OMSetStencilRef(pipeline->GetDesc().depthStencilState.stencilReference);

		m_boundDescriptorTables.clear();
		m_boundPushConstantRootParameters.clear();
		ClearDescriptorTableBindingError();
		if (pipeline->GetDesc().pipelineLayout != nullptr)
		{
			auto* nativePipelineLayout = dynamic_cast<IDX12PipelineLayoutAccess*>(pipeline->GetDesc().pipelineLayout.get());
			if (nativePipelineLayout != nullptr)
			{
				m_boundDescriptorTables = nativePipelineLayout->GetDescriptorTables();
				m_boundPushConstantRootParameters = nativePipelineLayout->GetPushConstantRootParameters();
			}
		}
        m_plannedRootDescriptorTables.assign(m_boundDescriptorTables.size(), PlannedRootDescriptorTable{});
        m_descriptorTablesDirty = true;

		m_boundPipeline = pipeline;
		m_boundComputePipeline.reset();
		m_bindingComputePipeline = false;
		m_recordedPipelineKeepAlive.push_back(pipeline);
#else
		(void)pipeline;
#endif
	}

	void NativeDX12CommandBuffer::BindComputePipeline(const std::shared_ptr<NLS::Render::RHIComputePipeline>& pipeline)
	{
#if defined(_WIN32)
		if (m_isChildCommandBuffer)
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::BindComputePipeline rejected compute work inside child bundle: " + m_debugName);
			m_childRecordingValid = false;
			return;
		}
		if (m_commandList == nullptr || pipeline == nullptr)
			return;

		auto* nativePipeline = dynamic_cast<IDX12ComputePipelineAccess*>(pipeline.get());
		if (nativePipeline == nullptr)
			return;

		ID3D12RootSignature* rootSig = nativePipeline->GetRootSignature();
		ID3D12PipelineState* pso = nativePipeline->GetPipelineState();
		if (rootSig == nullptr || pso == nullptr)
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::BindComputePipeline rejected invalid native pipeline: " + std::string(pipeline->GetDebugName()));
			ClearBoundPipelineState();
			return;
		}

		m_commandList->SetComputeRootSignature(rootSig);
		m_commandList->SetPipelineState(pso);

		m_boundDescriptorTables.clear();
		m_boundPushConstantRootParameters.clear();
		ClearDescriptorTableBindingError();
		if (pipeline->GetDesc().pipelineLayout != nullptr)
		{
			auto* nativePipelineLayout = dynamic_cast<IDX12PipelineLayoutAccess*>(pipeline->GetDesc().pipelineLayout.get());
			if (nativePipelineLayout != nullptr)
			{
				m_boundDescriptorTables = nativePipelineLayout->GetDescriptorTables();
				m_boundPushConstantRootParameters = nativePipelineLayout->GetPushConstantRootParameters();
			}
		}
        m_plannedRootDescriptorTables.assign(m_boundDescriptorTables.size(), PlannedRootDescriptorTable{});
        m_descriptorTablesDirty = true;

		m_boundPipeline.reset();
		m_boundComputePipeline = pipeline;
		m_bindingComputePipeline = true;
		m_recordedComputePipelineKeepAlive.push_back(pipeline);
#else
		(void)pipeline;
#endif
	}

	void NativeDX12CommandBuffer::BindBindingSet(uint32_t setIndex, const std::shared_ptr<NLS::Render::RHIBindingSet>& bindingSet)
	{
#if defined(_WIN32)
		if (m_commandList == nullptr || bindingSet == nullptr)
			return;

		auto* nativeBindingSet = ResolveDX12BindingSetAccess(bindingSet);
		if (nativeBindingSet == nullptr)
		{
			RemoveBoundBindingSet(setIndex);
			SetDescriptorTableBindingError(
				"BindBindingSet set " + std::to_string(setIndex) +
				" rejected binding set \"" + std::string(bindingSet->GetDebugName()) +
				"\" because it has no valid DX12 native binding set");
			return;
		}

		if (m_boundDescriptorTables.empty())
			return;

        bool changed = false;
        for (size_t index = 0; index < m_boundDescriptorTables.size(); ++index)
        {
            const auto& table = m_boundDescriptorTables[index];
            if (table.set != setIndex)
                continue;

            auto& planned = m_plannedRootDescriptorTables[index];
            if (planned.source == bindingSet.get())
                continue;

            if (!nativeBindingSet->IsCompatibleWithDescriptorTable(table))
            {
                RemoveBoundBindingSet(setIndex);
                SetDescriptorTableBindingError(
                    "BindBindingSet set " + std::to_string(setIndex) + " rejected binding set \"" + std::string(bindingSet->GetDebugName()) + "\" because it is incompatible with the bound DX12 pipeline layout");
                return;
            }
            const auto handle = nativeBindingSet->GetGPUHandle(setIndex, table.heapKind);
            auto* heap = nativeBindingSet->GetDescriptorHeap(table.heapKind);
            if (handle.ptr == 0 || heap == nullptr)
            {
                RemoveBoundBindingSet(setIndex);
                SetDescriptorTableBindingError(
                    "BindBindingSet set " + std::to_string(setIndex) + " rejected binding set \"" + std::string(bindingSet->GetDebugName()) + (heap == nullptr ? "\" because its descriptor heap is null" : "\" because its DX12 descriptor table GPU handle is zero"));
                return;
            }
            planned = {bindingSet.get(), heap, handle, false};
            changed = true;
        }
        if (changed)
        {
            m_recordedBindingSetKeepAlive.push_back(bindingSet);
            m_descriptorTablesDirty = true;
        }
#else
		(void)setIndex;
		(void)bindingSet;
#endif
	}

	void NativeDX12CommandBuffer::PushConstants(
		NLS::Render::ShaderStageMask stageMask,
		uint32_t offset,
		uint32_t size,
		const void* data)
	{
#if defined(_WIN32)
		if (m_commandList == nullptr || data == nullptr || size == 0u || (size % sizeof(uint32_t)) != 0u || (offset % sizeof(uint32_t)) != 0u)
			return;

		const uint64_t writeBegin = offset;
		const uint64_t writeEnd = writeBegin + size;
		const auto rootParameterIt = std::find_if(
			m_boundPushConstantRootParameters.begin(),
			m_boundPushConstantRootParameters.end(),
			[stageMask, writeBegin, writeEnd](const auto& rootParameter)
			{
				const auto stageOverlap = rootParameter.stageMask & stageMask;
				if (stageOverlap == NLS::Render::ShaderStageMask::None)
					return false;

				const uint64_t rangeBegin = rootParameter.offset;
				const uint64_t rangeEnd = rangeBegin + rootParameter.size;
				return writeBegin >= rangeBegin && writeEnd <= rangeEnd;
			});
		if (rootParameterIt == m_boundPushConstantRootParameters.end())
			return;

		const uint32_t destinationOffsetIn32BitValues = (offset - rootParameterIt->offset) / sizeof(uint32_t);
		const uint32_t valueCount = size / sizeof(uint32_t);
		const auto rootParameterIndex = rootParameterIt->rootParameterIndex;
		if (m_bindingComputePipeline)
			m_commandList->SetComputeRoot32BitConstants(rootParameterIndex, valueCount, data, destinationOffsetIn32BitValues);
		else
			m_commandList->SetGraphicsRoot32BitConstants(rootParameterIndex, valueCount, data, destinationOffsetIn32BitValues);
#else
		(void)stageMask;
		(void)offset;
		(void)size;
		(void)data;
#endif
	}

	void NativeDX12CommandBuffer::BindVertexBuffer(uint32_t slot, const NLS::Render::RHIVertexBufferView& view)
	{
#if defined(_WIN32)
		if (m_commandList == nullptr || view.buffer == nullptr)
			return;
		D3D12_VERTEX_BUFFER_VIEW vbView{};
		vbView.BufferLocation = view.buffer->GetGPUAddress() + view.offset;
		vbView.SizeInBytes = static_cast<UINT>(view.buffer->GetDesc().size - view.offset);
		vbView.StrideInBytes = view.stride;
		m_commandList->IASetVertexBuffers(slot, 1, &vbView);
		m_recordedBufferKeepAlive.push_back(view.buffer);
#else
		(void)slot;
		(void)view;
#endif
	}

	void NativeDX12CommandBuffer::BindIndexBuffer(const NLS::Render::RHIIndexBufferView& view)
	{
#if defined(_WIN32)
		if (m_commandList == nullptr || view.buffer == nullptr)
			return;
		D3D12_INDEX_BUFFER_VIEW ibView{};
		ibView.BufferLocation = view.buffer->GetGPUAddress() + view.offset;
		ibView.SizeInBytes = static_cast<UINT>(view.buffer->GetDesc().size - view.offset);
		ibView.Format = view.indexType == NLS::Render::IndexType::UInt16
			? DXGI_FORMAT_R16_UINT
			: DXGI_FORMAT_R32_UINT;
		m_commandList->IASetIndexBuffer(&ibView);
			m_indexBufferBound = true;
		m_recordedBufferKeepAlive.push_back(view.buffer);
#else
		(void)view;
#endif
	}

	void NativeDX12CommandBuffer::Draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance)
	{
#if defined(_WIN32)
		(void)DrawChecked(vertexCount, instanceCount, firstVertex, firstInstance);
#else
		(void)vertexCount;
		(void)instanceCount;
		(void)firstVertex;
		(void)firstInstance;
#endif
	}

	void NativeDX12CommandBuffer::DrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance)
	{
#if defined(_WIN32)
		(void)DrawIndexedChecked(indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
#else
		(void)indexCount;
		(void)instanceCount;
		(void)firstIndex;
		(void)vertexOffset;
		(void)firstInstance;
#endif
	}

	NLS::Render::RHICommandRecordingResult NativeDX12CommandBuffer::DrawChecked(
		uint32_t vertexCount,
		uint32_t instanceCount,
		uint32_t firstVertex,
		uint32_t firstInstance)
	{
#if defined(_WIN32)
		if (m_commandList == nullptr || m_boundPipeline == nullptr || !IsBoundGraphicsPipelineNativeValid())
		{
			return {
				NLS::Render::RHICommandRecordingStatusCode::InvalidArgument,
				"NativeDX12CommandBuffer::DrawChecked: graphics pipeline or command list is invalid"
			};
		}
		if (!FlushBoundDescriptorTablesIfDirty())
		{
			return {
				NLS::Render::RHICommandRecordingStatusCode::BackendFailure,
				"NativeDX12CommandBuffer::DrawChecked: descriptor table flush failed"
			};
		}
		if (!ValidateDescriptorTableBindings("Draw"))
		{
			return {
				NLS::Render::RHICommandRecordingStatusCode::BackendFailure,
				"NativeDX12CommandBuffer::DrawChecked: descriptor table binding failed"
			};
		}
		if (!HasInitializedRequiredRootDescriptorTables("Draw"))
		{
			return {
				NLS::Render::RHICommandRecordingStatusCode::InvalidArgument,
				"NativeDX12CommandBuffer::DrawChecked: required root descriptor tables are missing"
			};
		}
        if (NLS::Render::FrameDebugCaptureStore::Instance().IsCapturing())
        {
            NLS::Render::FrameDebugEvent drawEvent;
            drawEvent.type = NLS::Render::FrameDebugEventType::Draw;
            drawEvent.pipelineName = m_boundPipeline != nullptr ? m_boundPipeline->GetDesc().debugName : std::string{};
            drawEvent.countA = vertexCount;
            drawEvent.countB = instanceCount;
            drawEvent.countC = firstVertex;
            drawEvent.countD = static_cast<int32_t>(firstInstance);
            NLS::Render::FrameDebugCaptureStore::Instance().RecordEvent(std::move(drawEvent));
        }
        m_commandList->DrawInstanced(vertexCount, instanceCount, firstVertex, firstInstance);
        return {};
#else
		(void)vertexCount;
		(void)instanceCount;
		(void)firstVertex;
		(void)firstInstance;
		return {
			NLS::Render::RHICommandRecordingStatusCode::BackendFailure,
			"DX12 draw recording is only available on Windows"
		};
#endif
	}

	NLS::Render::RHICommandRecordingResult NativeDX12CommandBuffer::DrawIndexedChecked(
		uint32_t indexCount,
		uint32_t instanceCount,
		uint32_t firstIndex,
		int32_t vertexOffset,
		uint32_t firstInstance)
	{
#if defined(_WIN32)
		if (m_commandList == nullptr || m_boundPipeline == nullptr || !IsBoundGraphicsPipelineNativeValid())
		{
			return {
				NLS::Render::RHICommandRecordingStatusCode::InvalidArgument,
				"NativeDX12CommandBuffer::DrawIndexedChecked: graphics pipeline or command list is invalid"
			};
		}
		if (!FlushBoundDescriptorTablesIfDirty())
		{
			return {
				NLS::Render::RHICommandRecordingStatusCode::BackendFailure,
				"NativeDX12CommandBuffer::DrawIndexedChecked: descriptor table flush failed"
			};
		}
		if (!ValidateDescriptorTableBindings("DrawIndexed"))
		{
			return {
				NLS::Render::RHICommandRecordingStatusCode::BackendFailure,
				"NativeDX12CommandBuffer::DrawIndexedChecked: descriptor table binding failed"
			};
		}
		if (!HasInitializedRequiredRootDescriptorTables("DrawIndexed"))
		{
			return {
				NLS::Render::RHICommandRecordingStatusCode::InvalidArgument,
				"NativeDX12CommandBuffer::DrawIndexedChecked: required root descriptor tables are missing"
			};
		}
        if (NLS::Render::FrameDebugCaptureStore::Instance().IsCapturing())
        {
            NLS::Render::FrameDebugEvent drawEvent;
            drawEvent.type = NLS::Render::FrameDebugEventType::DrawIndexed;
            drawEvent.pipelineName = m_boundPipeline != nullptr ? m_boundPipeline->GetDesc().debugName : std::string{};
            drawEvent.countA = indexCount;
            drawEvent.countB = instanceCount;
            drawEvent.countC = firstIndex;
            drawEvent.countD = vertexOffset;
            NLS::Render::FrameDebugCaptureStore::Instance().RecordEvent(std::move(drawEvent));
        }
        m_commandList->DrawIndexedInstanced(indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
        return {};
#else
		(void)indexCount;
		(void)instanceCount;
		(void)firstIndex;
		(void)vertexOffset;
		(void)firstInstance;
		return {
			NLS::Render::RHICommandRecordingStatusCode::BackendFailure,
			"DX12 indexed draw recording is only available on Windows"
		};
#endif
	}

	void NativeDX12CommandBuffer::Dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ)
	{
#if defined(_WIN32)
		if (m_isChildCommandBuffer)
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::Dispatch rejected compute work inside child bundle: " + m_debugName);
			m_childRecordingValid = false;
			return;
		}
		if (m_commandList != nullptr &&
			m_boundComputePipeline != nullptr &&
			IsBoundComputePipelineNativeValid() &&
			FlushBoundDescriptorTablesIfDirty() &&
			ValidateDescriptorTableBindings("Dispatch") &&
			HasInitializedRequiredRootDescriptorTables("Dispatch"))
		{
            if (NLS::Render::FrameDebugCaptureStore::Instance().IsCapturing())
            {
                NLS::Render::FrameDebugEvent dispatchEvent;
                dispatchEvent.type = NLS::Render::FrameDebugEventType::Dispatch;
                dispatchEvent.pipelineName = m_boundComputePipeline->GetDesc().debugName;
                dispatchEvent.countA = groupCountX;
                dispatchEvent.countB = groupCountY;
                dispatchEvent.countC = groupCountZ;
                NLS::Render::FrameDebugCaptureStore::Instance().RecordEvent(std::move(dispatchEvent));
            }
            m_commandList->Dispatch(groupCountX, groupCountY, groupCountZ);
        }
#else
		(void)groupCountX;
		(void)groupCountY;
		(void)groupCountZ;
#endif
	}

		NLS::Render::RHICommandRecordingResult NativeDX12CommandBuffer::DrawIndirect(
			const std::shared_ptr<NLS::Render::RHIBuffer>& arguments, uint64_t offset)
		{ return RecordIndirect(arguments,offset,0); }

		NLS::Render::RHICommandRecordingResult NativeDX12CommandBuffer::DrawIndexedIndirect(
			const std::shared_ptr<NLS::Render::RHIBuffer>& arguments, uint64_t offset)
		{ return RecordIndirect(arguments,offset,1); }

		NLS::Render::RHICommandRecordingResult NativeDX12CommandBuffer::DispatchIndirect(
			const std::shared_ptr<NLS::Render::RHIBuffer>& arguments, uint64_t offset)
		{ return RecordIndirect(arguments,offset,2); }

		NLS::Render::RHICommandRecordingResult NativeDX12CommandBuffer::RecordIndirect(
			const std::shared_ptr<NLS::Render::RHIBuffer>& arguments, uint64_t offset, uint32_t kind)
		{
			using namespace NLS::Render;
			const uint32_t bytes = kind == 0 ? sizeof(RHIDrawIndirectArguments) : kind == 1 ? sizeof(RHIDrawIndexedIndirectArguments) : sizeof(RHIDispatchIndirectArguments);
			const auto valid = ValidateIndirectArguments(arguments,offset,bytes);
			if (!valid.Succeeded()) return valid;
#if defined(_WIN32)
			const auto native = arguments->GetNativeBufferHandle();
			if (!m_recording || m_isChildCommandBuffer || !m_commandList || kind > 2 ||
				native.backend != BackendType::DX12 || !native.handle ||
				(kind < 2 && (m_bindingComputePipeline || m_commandListType != D3D12_COMMAND_LIST_TYPE_DIRECT || !IsBoundGraphicsPipelineNativeValid())) ||
				(kind == 1 && !m_indexBufferBound) ||
				(kind == 2 && (!m_bindingComputePipeline || !m_activeRenderPassTransitions.empty() || !IsBoundComputePipelineNativeValid())))
				return {RHICommandRecordingStatusCode::InvalidArgument,"DX12 indirect command requires a recording primary list, matching pipeline and DX12 argument buffer"};
			if (!FlushBoundDescriptorTablesIfDirty() || !ValidateDescriptorTableBindings("Indirect") || !HasInitializedRequiredRootDescriptorTables("Indirect"))
				return {RHICommandRecordingStatusCode::BackendFailure,"DX12 indirect descriptor binding failed"};
			if (!m_indirectSignatures[kind])
			{
				D3D12_INDIRECT_ARGUMENT_DESC argument{};
				argument.Type = kind == 0 ? D3D12_INDIRECT_ARGUMENT_TYPE_DRAW : kind == 1 ? D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED : D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
				D3D12_COMMAND_SIGNATURE_DESC signature{};
				signature.ByteStride = bytes; signature.NumArgumentDescs = 1; signature.pArgumentDescs = &argument;
				if (FAILED(m_device->CreateCommandSignature(&signature,nullptr,IID_PPV_ARGS(&m_indirectSignatures[kind]))))
					return {RHICommandRecordingStatusCode::BackendFailure,"DX12 indirect command signature creation failed"};
			}
			m_recordedBufferKeepAlive.push_back(arguments);
            if (NLS::Render::FrameDebugCaptureStore::Instance().IsCapturing())
            {
                NLS::Render::FrameDebugEvent indirectEvent;
                indirectEvent.type = kind == 0 ? NLS::Render::FrameDebugEventType::DrawIndirect : kind == 1 ? NLS::Render::FrameDebugEventType::DrawIndexedIndirect :
                                                                                                              NLS::Render::FrameDebugEventType::DispatchIndirect;
                indirectEvent.countA = static_cast<uint32_t>(offset);
                indirectEvent.resourceName = arguments->GetDesc().debugName;
                NLS::Render::FrameDebugCaptureStore::Instance().RecordEvent(std::move(indirectEvent));
            }
            m_commandList->ExecuteIndirect(m_indirectSignatures[kind].Get(), 1, static_cast<ID3D12Resource*>(native.handle), offset, nullptr, 0);
            return {};
#else
			return {RHICommandRecordingStatusCode::BackendFailure,"DX12 indirect commands are only available on Windows"};
#endif
		}

		void NativeDX12CommandBuffer::CopyBuffer(
		const std::shared_ptr<NLS::Render::RHIBuffer>& source,
		const std::shared_ptr<NLS::Render::RHIBuffer>& destination,
		const NLS::Render::RHIBufferCopyRegion& region)
	{
#if defined(_WIN32)
		if (m_isChildCommandBuffer)
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::CopyBuffer rejected on child command buffer: " + m_debugName);
			m_childRecordingValid = false;
			return;
		}
		if (m_commandList == nullptr || source == nullptr || destination == nullptr)
			return;
		if (!IsValidDX12BufferCopyEndpoint(*source, *destination, m_debugName))
			return;

		auto srcHandle = source->GetNativeBufferHandle();
		auto dstHandle = destination->GetNativeBufferHandle();
		if (srcHandle.backend != NLS::Render::BackendType::DX12 || dstHandle.backend != NLS::Render::BackendType::DX12)
			return;

		auto* srcResource = static_cast<ID3D12Resource*>(srcHandle.handle);
		auto* dstResource = static_cast<ID3D12Resource*>(dstHandle.handle);
		if (srcResource == nullptr || dstResource == nullptr)
			return;

        if (NLS::Render::FrameDebugCaptureStore::Instance().IsCapturing())
        {
            NLS::Render::FrameDebugEvent copyEvent;
            copyEvent.type = NLS::Render::FrameDebugEventType::CopyBuffer;
            copyEvent.byteCount = region.size;
            NLS::Render::FrameDebugCaptureStore::Instance().RecordEvent(std::move(copyEvent));
        }
        m_commandList->CopyBufferRegion(dstResource, region.dstOffset, srcResource, region.srcOffset, region.size);
#else
		(void)source;
		(void)destination;
		(void)region;
#endif
	}

    NLS::Render::RHICommandRecordingResult NativeDX12CommandBuffer::WriteTimestamp(
        const std::shared_ptr<NLS::Render::RHITimestampQuery>& query, uint32_t index)
    {
#if defined(_WIN32)
        using namespace NLS::Render;
        if (!m_commandList || m_isChildCommandBuffer || m_commandListType != D3D12_COMMAND_LIST_TYPE_DIRECT || !query || index > 1)
            return {RHICommandRecordingStatusCode::InvalidArgument, "Invalid DX12 timestamp request"};
        const auto handle = query->GetNativeQueryHandle();
        auto* heap = handle.backend == BackendType::DX12 ? static_cast<ID3D12QueryHeap*>(handle.handle) : nullptr;
        if (!heap) return {RHICommandRecordingStatusCode::InvalidArgument, "Missing DX12 query heap"};
        m_recordedQueryKeepAlive.push_back(query);
        m_commandList->EndQuery(heap, D3D12_QUERY_TYPE_TIMESTAMP, index);
        if (index == 1)
        {
            const auto output = query->Results();
            const auto native = output ? output->GetNativeBufferHandle() : NativeHandle{};
            if (!output || output->GetDesc().size < 16 || native.backend != BackendType::DX12 || !native.handle)
                return {RHICommandRecordingStatusCode::InvalidArgument, "Missing timestamp result buffer"};
            m_commandList->ResolveQueryData(heap, D3D12_QUERY_TYPE_TIMESTAMP, 0, 2,
                static_cast<ID3D12Resource*>(native.handle), 0);
            m_recordedBufferKeepAlive.push_back(output);
        }
        return {};
#else
        return {NLS::Render::RHICommandRecordingStatusCode::BackendFailure, "DX12 timestamps are unavailable"};
#endif
    }

    void NativeDX12CommandBuffer::CopyBufferToTexture(const NLS::Render::RHIBufferToTextureCopyDesc& desc)
	{
#if defined(_WIN32)
		if (m_isChildCommandBuffer)
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::CopyBufferToTexture rejected on child command buffer: " + m_debugName);
			m_childRecordingValid = false;
			return;
		}
		if (m_commandList == nullptr || desc.source == nullptr || desc.destination == nullptr)
			return;

		auto srcHandle = desc.source->GetNativeBufferHandle();
		auto* srcResource = srcHandle.backend == NLS::Render::BackendType::DX12
			? static_cast<ID3D12Resource*>(srcHandle.handle)
			: nullptr;
		auto dstHandle = desc.destination->GetNativeImageHandle();
		auto* dstResource = dstHandle.backend == NLS::Render::BackendType::DX12
			? static_cast<ID3D12Resource*>(dstHandle.handle)
			: nullptr;
		if (srcResource == nullptr || dstResource == nullptr)
			return;

		const auto& destinationDesc = desc.destination->GetDesc();
		if (!IsValidDX12BufferToTextureCopyDesc(desc, desc.source->GetDesc(), destinationDesc))
			return;
        if (NLS::Render::FrameDebugCaptureStore::Instance().IsCapturing())
        {
            NLS::Render::FrameDebugEvent copyEvent;
            copyEvent.type = NLS::Render::FrameDebugEventType::CopyBufferToTexture;
            copyEvent.renderTarget = desc.destination;
            copyEvent.renderTargetName = destinationDesc.debugName;
            copyEvent.renderTargetWidth = destinationDesc.extent.width;
            copyEvent.renderTargetHeight = destinationDesc.extent.height;
            NLS::Render::FrameDebugCaptureStore::Instance().RecordEvent(std::move(copyEvent));
        }
        m_recordedBufferKeepAlive.push_back(desc.source);
        m_recordedTextureKeepAlive.push_back(desc.destination);

		DXGI_FORMAT format = NLS::Render::ToDXGIFormat(destinationDesc.format, destinationDesc.colorSpace);
		if (format == DXGI_FORMAT_UNKNOWN)
			return;

		const uint32_t sourceRowPitch = desc.rowPitch != 0u
			? desc.rowPitch
			: NLS::Render::CalculateTextureRowPitch(destinationDesc.format, desc.extent.width);
		const uint32_t minimumRowPitch = NLS::Render::CalculateTextureRowPitch(
			destinationDesc.format,
			desc.extent.width);
		if (sourceRowPitch == 0u || minimumRowPitch == 0u || sourceRowPitch < minimumRowPitch)
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::CopyBufferToTexture received an invalid source row pitch");
			return;
		}

		const uint32_t alignedRowPitch = (sourceRowPitch + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u) &
			~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u);
		if (alignedRowPitch != sourceRowPitch)
		{
			NLS_LOG_ERROR(
				"NativeDX12CommandBuffer::CopyBufferToTexture requires a 256-byte aligned row pitch; use UploadContext for repacked texture uploads");
			return;
		}
		if ((desc.bufferOffset % D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT) != 0u)
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::CopyBufferToTexture requires a 512-byte aligned buffer offset");
			return;
		}

		D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
		footprint.Offset = desc.bufferOffset;
		footprint.Footprint.Format = format;
		footprint.Footprint.Width = desc.extent.width;
		footprint.Footprint.Height = desc.extent.height;
		footprint.Footprint.Depth = 1;
		footprint.Footprint.RowPitch = sourceRowPitch;

		D3D12_TEXTURE_COPY_LOCATION srcLocation{};
		srcLocation.pResource = srcResource;
		srcLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
		srcLocation.PlacedFootprint = footprint;

		D3D12_TEXTURE_COPY_LOCATION dstLocation{};
		dstLocation.pResource = dstResource;
		dstLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		const uint32_t mipLevels = (std::max)(destinationDesc.mipLevels, 1u);
		dstLocation.SubresourceIndex = desc.arrayLayer * mipLevels + desc.mipLevel;

		D3D12_BOX srcBox{};
		srcBox.left = 0;
		srcBox.top = 0;
		srcBox.front = 0;
		srcBox.right = desc.extent.width;
		srcBox.bottom = desc.extent.height;
		srcBox.back = 1;

        const auto* formatDesc = NLS::Render::GetTextureFormatDescriptor(destinationDesc.format);
        const uint64_t slicePitch = desc.slicePitch ? desc.slicePitch :
            uint64_t(sourceRowPitch) * ((desc.extent.height + formatDesc->blockHeight - 1u) / formatDesc->blockHeight);
        for (uint32_t z = 0; z < desc.extent.depth; ++z)
        {
            srcLocation.PlacedFootprint.Offset = desc.bufferOffset + uint64_t(z) * slicePitch;
            m_commandList->CopyTextureRegion(&dstLocation, desc.textureOffset.x,
                desc.textureOffset.y, desc.textureOffset.z + z, &srcLocation, &srcBox);
        }
#else
		(void)desc;
#endif
	}

	void NativeDX12CommandBuffer::CopyTexture(const NLS::Render::RHITextureCopyDesc& desc)
	{
#if defined(_WIN32)
		if (m_isChildCommandBuffer)
		{
			NLS_LOG_ERROR("NativeDX12CommandBuffer::CopyTexture rejected on child command buffer: " + m_debugName);
			m_childRecordingValid = false;
			return;
		}
		if (m_commandList == nullptr || desc.source == nullptr || desc.destination == nullptr)
			return;

		auto srcHandle = desc.source->GetNativeImageHandle();
		auto* srcResource = srcHandle.backend == NLS::Render::BackendType::DX12
			? static_cast<ID3D12Resource*>(srcHandle.handle)
			: nullptr;
		auto dstHandle = desc.destination->GetNativeImageHandle();
		auto* dstResource = dstHandle.backend == NLS::Render::BackendType::DX12
			? static_cast<ID3D12Resource*>(dstHandle.handle)
			: nullptr;
		if (srcResource == nullptr || dstResource == nullptr)
			return;

        if (NLS::Render::FrameDebugCaptureStore::Instance().IsCapturing())
        {
            NLS::Render::FrameDebugEvent copyEvent;
            copyEvent.type = NLS::Render::FrameDebugEventType::CopyTexture;
            copyEvent.renderTarget = desc.destination;
            copyEvent.renderTargetName = desc.destination->GetDesc().debugName;
            copyEvent.renderTargetWidth = desc.destination->GetDesc().extent.width;
            copyEvent.renderTargetHeight = desc.destination->GetDesc().extent.height;
            NLS::Render::FrameDebugCaptureStore::Instance().RecordEvent(std::move(copyEvent));
        }

        D3D12_TEXTURE_COPY_LOCATION srcLocation{};
        srcLocation.pResource = srcResource;
		srcLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		srcLocation.SubresourceIndex = desc.sourceRange.baseMipLevel;

		D3D12_TEXTURE_COPY_LOCATION dstLocation{};
		dstLocation.pResource = dstResource;
		dstLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		dstLocation.SubresourceIndex = desc.destinationRange.baseMipLevel;

		D3D12_BOX srcBox{};
		srcBox.left = desc.sourceOffset.x;
		srcBox.top = desc.sourceOffset.y;
		srcBox.front = desc.sourceOffset.z;
		srcBox.right = desc.sourceOffset.x + desc.extent.width;
		srcBox.bottom = desc.sourceOffset.y + desc.extent.height;
		srcBox.back = desc.sourceOffset.z + desc.extent.depth;

		m_commandList->CopyTextureRegion(&dstLocation, desc.destinationOffset.x, desc.destinationOffset.y, desc.destinationOffset.z, &srcLocation, &srcBox);
#else
		(void)desc;
#endif
	}

	NLS::Render::RHIBarrierDesc NativeDX12CommandBuffer::FilterBarrierDesc(
		const NLS::Render::RHIBarrierDesc& barrier) const
	{
#if defined(_WIN32)
		NLS::Render::RHIBarrierDesc filtered;
			filtered.statesAreExplicit = barrier.statesAreExplicit;
		filtered.bufferBarriers = barrier.bufferBarriers;
		filtered.textureBarriers.reserve(barrier.textureBarriers.size());

		for (const auto& textureBarrier : barrier.textureBarriers)
		{
			if (textureBarrier.texture == nullptr)
				continue;

			if (auto* nativeTexture = dynamic_cast<NativeDX12Texture*>(textureBarrier.texture.get());
					nativeTexture != nullptr && !barrier.statesAreExplicit &&
				ShouldFilterUnresolvedPartialTextureBarrier(*nativeTexture, textureBarrier))
			{
				nativeTexture->MarkPartialStateDirty();
				continue;
			}

			filtered.textureBarriers.push_back(textureBarrier);
		}

            if (m_commandListType == D3D12_COMMAND_LIST_TYPE_COMPUTE)
            {
                const auto computeReadState = [](const NLS::Render::ResourceState state)
                {
                    using NLS::Render::ResourceState;
                    const auto bits = static_cast<uint32_t>(state);
                    return (bits & static_cast<uint32_t>(ResourceState::ShaderRead)) != 0u
                        ? static_cast<ResourceState>((bits & ~static_cast<uint32_t>(ResourceState::ShaderRead)) |
                            static_cast<uint32_t>(ResourceState::ShaderReadNonPixel)) : state;
                };
                for (auto& transition : filtered.bufferBarriers)
                    if (transition.buffer != nullptr &&
                        transition.buffer->GetDesc().memoryUsage == NLS::Render::MemoryUsage::GPUOnly)
                        transition.after = computeReadState(transition.after);
                for (auto& transition : filtered.textureBarriers)
                    transition.after = computeReadState(transition.after);
            }

		return filtered;
#else
		(void)barrier;
		return {};
#endif
	}

        NLS::Render::RHIBarrierDesc NativeDX12CommandBuffer::BuildQueueReleaseBarriers(
            const NLS::Render::RHIBarrierDesc& desc) const
        {
            NLS::Render::RHIBarrierDesc release;
#if defined(_WIN32)
            if (m_commandListType != D3D12_COMMAND_LIST_TYPE_COMPUTE)
                return release;
            const auto graphicsOnly = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                D3D12_RESOURCE_STATE_RENDER_TARGET | D3D12_RESOURCE_STATE_DEPTH_READ |
                D3D12_RESOURCE_STATE_DEPTH_WRITE;
            for (auto transition : desc.bufferBarriers)
            {
                if (transition.buffer == nullptr ||
                    transition.buffer->GetDesc().memoryUsage != NLS::Render::MemoryUsage::GPUOnly ||
                    (ToD3D12ResourceState(transition.before) & graphicsOnly) == 0u)
                    continue;
                release.bufferBarriers.push_back(std::move(transition));
            }
            for (auto transition : desc.textureBarriers)
            {
                if (transition.texture == nullptr ||
                    (ToD3D12ResourceState(transition.before) & graphicsOnly) == 0u)
                    continue;
                release.textureBarriers.push_back(std::move(transition));
            }
#endif
            return release;
        }

	NLS::Render::RHICommandRecordingResult NativeDX12CommandBuffer::BarrierChecked(
		const NLS::Render::RHIBarrierDesc& barrierDesc)
	{
#if defined(_WIN32)
		if (m_isChildCommandBuffer)
		{
			m_childRecordingValid = false;
			return {
				NLS::Render::RHICommandRecordingStatusCode::InvalidArgument,
				"NativeDX12CommandBuffer::Barrier rejected on child command buffer"
			};
		}
		if (m_commandList == nullptr)
		{
			return {
				NLS::Render::RHICommandRecordingStatusCode::InvalidArgument,
				"NativeDX12CommandBuffer::Barrier: command list is null"
			};
		}

		const auto filteredBarrierDesc = FilterBarrierDesc(barrierDesc);
            if (m_commandListType == D3D12_COMMAND_LIST_TYPE_COMPUTE)
            {
                const auto graphicsOnly = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                    D3D12_RESOURCE_STATE_RENDER_TARGET | D3D12_RESOURCE_STATE_DEPTH_READ |
                    D3D12_RESOURCE_STATE_DEPTH_WRITE;
                const auto invalidState = [graphicsOnly](const auto& transition)
                {
                    return ((ToD3D12ResourceState(transition.before) |
                        ToD3D12ResourceState(transition.after)) & graphicsOnly) != 0u;
                };
                for (const auto& transition : filteredBarrierDesc.bufferBarriers)
                    if (transition.buffer != nullptr &&
                        transition.buffer->GetDesc().memoryUsage == NLS::Render::MemoryUsage::GPUOnly &&
                        invalidState(transition))
                        return { NLS::Render::RHICommandRecordingStatusCode::InvalidArgument,
                            "DX12 Compute barrier requires a Graphics queue release: " +
                                std::string(transition.buffer->GetDebugName()) };
                for (const auto& transition : filteredBarrierDesc.textureBarriers)
                    if (transition.texture != nullptr && invalidState(transition))
                        return { NLS::Render::RHICommandRecordingStatusCode::InvalidArgument,
                            "DX12 Compute barrier requires a Graphics queue release: " +
                                std::string(transition.texture->GetDebugName()) };
            }
		std::vector<D3D12_RESOURCE_BARRIER> barriers;

		for (const auto& bufferBarrier : filteredBarrierDesc.bufferBarriers)
		{
			if (bufferBarrier.buffer == nullptr)
				continue;
			const auto& bufferDesc = bufferBarrier.buffer->GetDesc();
			if (bufferDesc.memoryUsage == NLS::Render::MemoryUsage::CPUToGPU ||
				bufferDesc.memoryUsage == NLS::Render::MemoryUsage::GPUToCPU)
			{
				auto effectiveBefore = bufferBarrier.before;
					if (!barrierDesc.statesAreExplicit && effectiveBefore == NLS::Render::ResourceState::Unknown)
					effectiveBefore = bufferBarrier.buffer->GetState();
				if (IsLegalCpuVisibleBufferTransition(*bufferBarrier.buffer, effectiveBefore, bufferBarrier.after))
					continue;

				NLS_LOG_ERROR(
					"NativeDX12CommandBuffer::Barrier rejected illegal CPU-visible buffer state transition: " +
					std::string(bufferBarrier.buffer->GetDebugName()));
				continue;
			}

			auto bufferHandle = bufferBarrier.buffer->GetNativeBufferHandle();
			auto* resource = bufferHandle.backend == NLS::Render::BackendType::DX12
				? static_cast<ID3D12Resource*>(bufferHandle.handle)
				: nullptr;
			if (resource == nullptr)
				continue;

			auto effectiveBefore = bufferBarrier.before;
				if (!barrierDesc.statesAreExplicit && effectiveBefore == NLS::Render::ResourceState::Unknown && bufferBarrier.buffer != nullptr)
				effectiveBefore = bufferBarrier.buffer->GetState();
			const auto stateBefore = ToD3D12ResourceState(effectiveBefore);
			const auto stateAfter = ToD3D12ResourceState(bufferBarrier.after);
			D3D12_RESOURCE_BARRIER barrier{};
			if (stateBefore == stateAfter)
			{
				if ((stateAfter & D3D12_RESOURCE_STATE_UNORDERED_ACCESS) == 0)
					continue;
				barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
				barrier.UAV.pResource = resource;
				barriers.push_back(barrier);
				continue;
			}

			barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barrier.Transition.pResource = resource;
			barrier.Transition.StateBefore = stateBefore;
			barrier.Transition.StateAfter = stateAfter;
			barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			barriers.push_back(barrier);
				if (auto* nativeBuffer = dynamic_cast<NativeDX12Buffer*>(bufferBarrier.buffer.get());
                    nativeBuffer != nullptr && !barrierDesc.statesAreExplicit)
				nativeBuffer->SetState(bufferBarrier.after);
		}

		for (const auto& textureBarrier : filteredBarrierDesc.textureBarriers)
		{
			if (textureBarrier.texture == nullptr)
				continue;

			auto textureHandle = textureBarrier.texture->GetNativeImageHandle();
			auto* resource = textureHandle.backend == NLS::Render::BackendType::DX12
				? static_cast<ID3D12Resource*>(textureHandle.handle)
				: nullptr;
			if (resource == nullptr)
				continue;

			const bool coversWholeTexture =
				NLS::Render::DoesDX12BarrierRangeCoverWholeTexture(
					textureBarrier.texture->GetDesc(),
					textureBarrier.subresourceRange);
			auto effectiveBefore = textureBarrier.before;
			auto* nativeTexture = dynamic_cast<NativeDX12Texture*>(textureBarrier.texture.get());
				const bool wholeTextureStateKnown = barrierDesc.statesAreExplicit ||
					(nativeTexture == nullptr
					? m_partialTextureStateDirty.find(textureBarrier.texture.get()) == m_partialTextureStateDirty.end()
						: !nativeTexture->HasPartialStateDirty());
				if (!barrierDesc.statesAreExplicit && effectiveBefore == NLS::Render::ResourceState::Unknown && wholeTextureStateKnown)
			{
				effectiveBefore = textureBarrier.texture->GetState();
			}
			if (effectiveBefore == NLS::Render::ResourceState::Unknown &&
				!wholeTextureStateKnown &&
				!coversWholeTexture &&
				IsD3D12CommonPromotionAllowedForTexture(textureBarrier.after))
			{
				if (nativeTexture != nullptr)
					nativeTexture->MarkPartialStateDirty();
				m_partialTextureStateDirty.insert(textureBarrier.texture.get());
				continue;
			}
			const auto stateBefore = ToD3D12ResourceState(effectiveBefore);
			const auto stateAfter = ToD3D12ResourceState(textureBarrier.after);
			D3D12_RESOURCE_BARRIER barrier{};
			if (stateBefore == stateAfter)
			{
				if ((stateAfter & D3D12_RESOURCE_STATE_UNORDERED_ACCESS) == 0)
				{
					continue;
				}
				barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
				barrier.UAV.pResource = resource;
				barriers.push_back(barrier);
				continue;
			}

			barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barrier.Transition.pResource = resource;
			barrier.Transition.StateBefore = stateBefore;
			barrier.Transition.StateAfter = ToD3D12ResourceState(textureBarrier.after);
			if (coversWholeTexture)
			{
				barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
				barriers.push_back(barrier);
			}
			else
			{
				const auto subresourceIndices =
					NLS::Render::BuildDX12BarrierSubresourceIndices(
						textureBarrier.texture->GetDesc(),
						textureBarrier.subresourceRange);
				if (subresourceIndices.empty())
					continue;
				for (const auto subresourceIndex : subresourceIndices)
				{
					barrier.Transition.Subresource = subresourceIndex;
					barriers.push_back(barrier);
				}
			}
				if (barrierDesc.statesAreExplicit)
                    continue;
				if (coversWholeTexture)
			{
				if (nativeTexture != nullptr)
					nativeTexture->SetState(textureBarrier.after);
			}
			else
			{
				if (nativeTexture != nullptr)
					nativeTexture->MarkPartialStateDirty();
				m_partialTextureStateDirty.insert(textureBarrier.texture.get());
			}
		}

		if (!barriers.empty())
			m_commandList->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
		return {};
#else
		(void)barrierDesc;
		return {
			NLS::Render::RHICommandRecordingStatusCode::BackendFailure,
			"DX12 command barrier is only available on Windows"
		};
#endif
	}

        void NativeDX12CommandBuffer::CommitResourceStates(const NLS::Render::RHIBarrierDesc& desc)
        {
            for (const auto& barrier : desc.bufferBarriers)
                if (auto* buffer = dynamic_cast<NativeDX12Buffer*>(barrier.buffer.get()); buffer != nullptr &&
                    buffer->GetDesc().memoryUsage == NLS::Render::MemoryUsage::GPUOnly)
                    buffer->SetState(barrier.after);
            for (const auto& barrier : desc.textureBarriers)
            {
                if (auto* texture = dynamic_cast<NativeDX12Texture*>(barrier.texture.get()))
                {
                    if (NLS::Render::DoesDX12BarrierRangeCoverWholeTexture(texture->GetDesc(), barrier.subresourceRange))
                        texture->SetState(barrier.after);
                    else
                        texture->MarkPartialStateDirty();
                }
            }
        }
		void NativeDX12CommandBuffer::Barrier(const NLS::Render::RHIBarrierDesc& barrierDesc)
	{
        if (NLS::Render::FrameDebugCaptureStore::Instance().IsCapturing())
        {
            NLS::Render::FrameDebugEvent barrierEvent;
            barrierEvent.type = NLS::Render::FrameDebugEventType::Barrier;
            NLS::Render::FrameDebugCaptureStore::Instance().RecordEvent(std::move(barrierEvent));
        }
        (void)BarrierChecked(barrierDesc);
    }

    bool NativeDX12CommandBuffer::IsChildCommandBuffer() const
	{
		return m_isChildCommandBuffer;
	}

	bool NativeDX12CommandBuffer::CanExecuteChildCommandBuffers() const
	{
		return !m_isChildCommandBuffer
#if defined(_WIN32)
			&& m_commandListType == D3D12_COMMAND_LIST_TYPE_DIRECT
#endif
			;
	}

	bool NativeDX12CommandBuffer::IsClosedForSubmission() const
	{
		return !m_recording && m_hasClosedRecording && !m_isChildCommandBuffer;
	}

	NLS::Render::RHICommandRecordingResult NativeDX12CommandBuffer::ExecuteChildCommandBuffer(
		const std::shared_ptr<NLS::Render::RHICommandBuffer>& childCommandBuffer)
	{
#if defined(_WIN32)
		if (m_commandList == nullptr)
		{
			return {
				NLS::Render::RHICommandRecordingStatusCode::InvalidArgument,
				"NativeDX12CommandBuffer::ExecuteChildCommandBuffer: parent command list is null"
			};
		}
		if (!CanExecuteChildCommandBuffers() || !m_recording)
		{
			return {
				NLS::Render::RHICommandRecordingStatusCode::InvalidArgument,
				"NativeDX12CommandBuffer::ExecuteChildCommandBuffer: parent must be a recording direct command list"
			};
		}
		auto* nativeChild = dynamic_cast<NativeDX12CommandBuffer*>(childCommandBuffer.get());
		if (nativeChild == nullptr || !nativeChild->IsChildCommandBuffer() || nativeChild->GetCommandList() == nullptr)
		{
			return {
				NLS::Render::RHICommandRecordingStatusCode::InvalidArgument,
				"NativeDX12CommandBuffer::ExecuteChildCommandBuffer: child command list is invalid"
			};
		}
		if (nativeChild->m_commandListType != D3D12_COMMAND_LIST_TYPE_BUNDLE ||
			nativeChild->IsRecording() ||
			!nativeChild->m_hasClosedRecording ||
			!nativeChild->m_childRecordingValid)
		{
			return {
				NLS::Render::RHICommandRecordingStatusCode::InvalidArgument,
				"NativeDX12CommandBuffer::ExecuteChildCommandBuffer: child bundle must be closed and valid before execution"
			};
		}
		ID3D12DescriptorHeap* activeHeaps[2] = {};
		UINT activeHeapCount = 0;
		if (nativeChild->m_currentResourceDescriptorHeap != nullptr)
			activeHeaps[activeHeapCount++] = nativeChild->m_currentResourceDescriptorHeap;
		if (nativeChild->m_currentSamplerDescriptorHeap != nullptr)
			activeHeaps[activeHeapCount++] = nativeChild->m_currentSamplerDescriptorHeap;
		if (activeHeapCount > 0)
		{
			m_commandList->SetDescriptorHeaps(activeHeapCount, activeHeaps);
			m_currentResourceDescriptorHeap = nativeChild->m_currentResourceDescriptorHeap;
			m_currentSamplerDescriptorHeap = nativeChild->m_currentSamplerDescriptorHeap;
			m_descriptorHeapsSet = true;
		}
		m_commandList->ExecuteBundle(nativeChild->GetCommandList());
		InvalidateParentStateAfterChildExecution();
		return {};
#else
		(void)childCommandBuffer;
		return {
			NLS::Render::RHICommandRecordingStatusCode::BackendFailure,
			"DX12 child command buffer execution is only available on Windows"
		};
#endif
	}

#if defined(_WIN32)
	ID3D12GraphicsCommandList* NativeDX12CommandBuffer::GetCommandList() const
	{
		return m_commandList.Get();
	}

	DXGI_FORMAT NativeDX12CommandBuffer::ToDXGIFormat(NLS::Render::TextureFormat format)
	{
		const DXGI_FORMAT dxgiFormat = NLS::Render::ToDXGIFormat(format);
		return dxgiFormat != DXGI_FORMAT_UNKNOWN ? dxgiFormat : DXGI_FORMAT_R8G8B8A8_UNORM;
	}

	uint32_t NativeDX12CommandBuffer::GetBytesPerPixel(DXGI_FORMAT format)
	{
		const uint32_t bytesPerPixel = NLS::Render::GetDXGIFormatBytesPerPixel(format);
		return bytesPerPixel != 0u ? bytesPerPixel : 4u;
	}

	D3D12_RESOURCE_STATES NativeDX12CommandBuffer::ToD3D12ResourceState(NLS::Render::ResourceState state)
	{
		D3D12_RESOURCE_STATES result = D3D12_RESOURCE_STATE_COMMON;
		if (static_cast<uint32_t>(state) & static_cast<uint32_t>(NLS::Render::ResourceState::CopySrc))
			result |= D3D12_RESOURCE_STATE_COPY_SOURCE;
		if (static_cast<uint32_t>(state) & static_cast<uint32_t>(NLS::Render::ResourceState::CopyDst))
			result |= D3D12_RESOURCE_STATE_COPY_DEST;
		if (static_cast<uint32_t>(state) & static_cast<uint32_t>(NLS::Render::ResourceState::VertexBuffer))
			result |= D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
		if (static_cast<uint32_t>(state) & static_cast<uint32_t>(NLS::Render::ResourceState::IndexBuffer))
			result |= D3D12_RESOURCE_STATE_INDEX_BUFFER;
			if (static_cast<uint32_t>(state) & static_cast<uint32_t>(NLS::Render::ResourceState::IndirectArgument))
				result |= D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
		if (static_cast<uint32_t>(state) & static_cast<uint32_t>(NLS::Render::ResourceState::UniformBuffer))
			result |= D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
		if (static_cast<uint32_t>(state) & static_cast<uint32_t>(NLS::Render::ResourceState::ShaderRead))
			result |= D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
			if (static_cast<uint32_t>(state) & static_cast<uint32_t>(NLS::Render::ResourceState::ShaderReadNonPixel))
				result |= D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
		if (static_cast<uint32_t>(state) & static_cast<uint32_t>(NLS::Render::ResourceState::ShaderWrite))
			result |= D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
		if (static_cast<uint32_t>(state) & static_cast<uint32_t>(NLS::Render::ResourceState::RenderTarget))
			result |= D3D12_RESOURCE_STATE_RENDER_TARGET;
		if (static_cast<uint32_t>(state) & static_cast<uint32_t>(NLS::Render::ResourceState::DepthRead))
			result |= D3D12_RESOURCE_STATE_DEPTH_READ;
		if (static_cast<uint32_t>(state) & static_cast<uint32_t>(NLS::Render::ResourceState::DepthWrite))
			result |= D3D12_RESOURCE_STATE_DEPTH_WRITE;
		if (static_cast<uint32_t>(state) & static_cast<uint32_t>(NLS::Render::ResourceState::Present))
			result |= D3D12_RESOURCE_STATE_PRESENT;
		if (state == NLS::Render::ResourceState::GenericRead)
			result = D3D12_RESOURCE_STATE_GENERIC_READ;
		return result;
	}
#endif

    NativeDX12CommandPool::NativeDX12CommandPool(
        ID3D12Device* device,
        ID3D12CommandQueue* queue,
        NLS::Render::QueueType queueType,
#if defined(_WIN32)
        D3D12_COMMAND_LIST_TYPE commandListType,
        std::shared_ptr<NativeDX12CommandBuffer::ResolvedGpuQueueState> queueState,
#else
        int commandListType,
#endif
        const std::string& debugName)
        : m_device(device)
        , m_queue(queue)
        , m_queueType(queueType)
        , m_commandListType(commandListType)
#if defined(_WIN32)
        , m_resolvedQueueState(std::move(queueState))
#endif
        , m_debugName(debugName)
    {
	}

	std::string_view NativeDX12CommandPool::GetDebugName() const
	{
		return m_debugName;
	}

	NLS::Render::QueueType NativeDX12CommandPool::GetQueueType() const
	{
		return m_queueType;
	}

	std::shared_ptr<NLS::Render::RHICommandBuffer> NativeDX12CommandPool::CreateCommandBuffer(std::string debugName)
	{
        return std::make_shared<NativeDX12CommandBuffer>(
            m_device,
            m_queue,
            m_commandListType,
#if defined(_WIN32)
            m_resolvedQueueState,
#endif
            debugName.empty() ? m_debugName : debugName);
    }

	std::shared_ptr<NLS::Render::RHICommandBuffer> NativeDX12CommandPool::CreateChildCommandBuffer(std::string debugName)
	{
#if defined(_WIN32)
		if (m_commandListType != D3D12_COMMAND_LIST_TYPE_DIRECT)
			return nullptr;
        return std::make_shared<NativeDX12CommandBuffer>(
            m_device,
            m_queue,
            D3D12_COMMAND_LIST_TYPE_BUNDLE,
            nullptr,
            debugName.empty() ? m_debugName + "Child" : debugName);
#else
		(void)debugName;
		return nullptr;
#endif
	}

	void NativeDX12CommandPool::Reset()
	{
	}
}
