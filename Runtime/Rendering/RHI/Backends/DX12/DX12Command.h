#pragma once

#include <memory>
#include <array>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "Profiling/Profiler.h"
#include "Rendering/RHI/Backends/DX12/DX12Access.h"
#include "Rendering/RHI/Backends/DX12/DX12PipelineLayoutUtils.h"
#include "Rendering/RHI/Core/RHICommand.h"

struct ID3D12CommandQueue;
struct ID3D12DescriptorHeap;
struct ID3D12Device;
struct ID3D12GraphicsCommandList;
struct ID3D12PipelineState;
struct ID3D12Resource;
struct ID3D12RootSignature;

#if defined(_WIN32)
#include <d3d12.h>
#include <wrl/client.h>
#undef CreateSemaphore
#endif

namespace NLS::Render
{
	class NativeDX12CommandBuffer final : public NLS::Render::RHICommandBuffer
	{
	public:
#if defined(_WIN32)
        struct ResolvedGpuQueueState;
        NativeDX12CommandBuffer(
            ID3D12Device* device,
            ID3D12CommandQueue* queue,
            D3D12_COMMAND_LIST_TYPE commandListType,
            std::shared_ptr<NativeDX12CommandBuffer::ResolvedGpuQueueState> queueState,
            const std::string& debugName);
#else
		NativeDX12CommandBuffer(
			ID3D12Device* device,
			ID3D12CommandQueue* queue,
			int commandListType,
			const std::string& debugName);
#endif
		~NativeDX12CommandBuffer() override;

		std::string_view GetDebugName() const override;
		void Begin() override;
		void End() override;
		void Reset() override;
		void ResetAndReleaseReferences() override;
		bool IsRecording() const override;
		NLS::Render::NativeHandle GetNativeCommandBuffer() const override;
		void BeginGpuProfileScope(std::string_view name, std::string_view sourceFunction) override;
		void EndGpuProfileScope() override;
		void BeginRenderPass(const NLS::Render::RHIRenderPassDesc& desc) override;
		void EndRenderPass() override;
		void SetViewport(const NLS::Render::RHIViewport& viewport) override;
		void SetScissor(const NLS::Render::RHIRect2D& rect) override;
		void BindGraphicsPipeline(const std::shared_ptr<NLS::Render::RHIGraphicsPipeline>& pipeline) override;
		void BindComputePipeline(const std::shared_ptr<NLS::Render::RHIComputePipeline>& pipeline) override;
		void BindBindingSet(uint32_t setIndex, const std::shared_ptr<NLS::Render::RHIBindingSet>& bindingSet) override;
		void PushConstants(NLS::Render::ShaderStageMask stageMask, uint32_t offset, uint32_t size, const void* data) override;
		void BindVertexBuffer(uint32_t slot, const NLS::Render::RHIVertexBufferView& view) override;
		void BindIndexBuffer(const NLS::Render::RHIIndexBufferView& view) override;
		void Draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) override;
		void DrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) override;
		NLS::Render::RHICommandRecordingResult DrawChecked(
			uint32_t vertexCount,
			uint32_t instanceCount,
			uint32_t firstVertex,
			uint32_t firstInstance) override;
		NLS::Render::RHICommandRecordingResult DrawIndexedChecked(
			uint32_t indexCount,
			uint32_t instanceCount,
			uint32_t firstIndex,
			int32_t vertexOffset,
			uint32_t firstInstance) override;
		void Dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) override;
        NLS::Render::RHICommandRecordingResult WriteTimestamp(const std::shared_ptr<NLS::Render::RHITimestampQuery>& query, uint32_t index) override;
			NLS::Render::RHICommandRecordingResult DrawIndirect(const std::shared_ptr<NLS::Render::RHIBuffer>& arguments, uint64_t offset = 0) override;
			NLS::Render::RHICommandRecordingResult DrawIndexedIndirect(const std::shared_ptr<NLS::Render::RHIBuffer>& arguments, uint64_t offset = 0) override;
			NLS::Render::RHICommandRecordingResult DispatchIndirect(const std::shared_ptr<NLS::Render::RHIBuffer>& arguments, uint64_t offset = 0) override;
		void CopyBuffer(
			const std::shared_ptr<NLS::Render::RHIBuffer>& source,
			const std::shared_ptr<NLS::Render::RHIBuffer>& destination,
			const NLS::Render::RHIBufferCopyRegion& region) override;
		void CopyBufferToTexture(const NLS::Render::RHIBufferToTextureCopyDesc& desc) override;
		void CopyTexture(const NLS::Render::RHITextureCopyDesc& desc) override;
		NLS::Render::RHIBarrierDesc FilterBarrierDesc(const NLS::Render::RHIBarrierDesc& barrier) const override;
			NLS::Render::RHIBarrierDesc BuildQueueReleaseBarriers(const NLS::Render::RHIBarrierDesc& barrier) const override;
		void CommitResourceStates(const NLS::Render::RHIBarrierDesc& barrier) override;
		bool IsClosedForSubmission() const override;
		NLS::Render::RHICommandRecordingResult BarrierChecked(const NLS::Render::RHIBarrierDesc& barrier) override;
		void Barrier(const NLS::Render::RHIBarrierDesc& barrier) override;
		bool IsChildCommandBuffer() const override;
		bool CanExecuteChildCommandBuffers() const override;
		NLS::Render::RHICommandRecordingResult ExecuteChildCommandBuffer(
			const std::shared_ptr<NLS::Render::RHICommandBuffer>& childCommandBuffer) override;

#if defined(_WIN32)
		ID3D12GraphicsCommandList* GetCommandList() const;
		static DXGI_FORMAT ToDXGIFormat(NLS::Render::TextureFormat format);
		static uint32_t GetBytesPerPixel(DXGI_FORMAT format);
		static D3D12_RESOURCE_STATES ToD3D12ResourceState(NLS::Render::ResourceState state);
#endif

	private:
		void EndPendingGpuProfileScopes();
		void ClearBoundPipelineState();
			NLS::Render::RHICommandRecordingResult RecordIndirect(const std::shared_ptr<NLS::Render::RHIBuffer>& arguments, uint64_t offset, uint32_t kind);
#if defined(_WIN32)
		struct ResolvedGpuBatch;
		bool EnsureResolvedGpuState(ResolvedGpuQueueState& state);
		void PumpResolvedGpuSpans(ResolvedGpuQueueState& state);
		bool IsBoundGraphicsPipelineNativeValid() const;
		bool IsBoundComputePipelineNativeValid() const;
		bool FlushBoundDescriptorTables();
		bool FlushBoundDescriptorTablesIfDirty();
		bool HasInitializedRequiredRootDescriptorTables(std::string_view operationName) const;
		bool ValidateDescriptorTableBindings(std::string_view operationName) const;
		void SetDescriptorTableBindingError(std::string message);
		void ClearDescriptorTableBindingError();
		void RemoveBoundBindingSet(uint32_t setIndex);
		void InvalidateParentStateAfterChildExecution();
#endif

		std::string m_debugName;
		bool m_recording = false;
			bool m_indexBufferBound = false;
		bool m_isChildCommandBuffer = false;
		bool m_hasClosedRecording = false;
		bool m_childRecordingValid = true;
#if defined(_WIN32)
		ID3D12Device* m_device = nullptr;
		ID3D12CommandQueue* m_queue = nullptr;
		D3D12_COMMAND_LIST_TYPE m_commandListType = D3D12_COMMAND_LIST_TYPE_DIRECT;
		Microsoft::WRL::ComPtr<ID3D12CommandAllocator> m_allocator;
		Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> m_commandList;
			std::array<Microsoft::WRL::ComPtr<ID3D12CommandSignature>,3> m_indirectSignatures;
		ID3D12DescriptorHeap* m_currentResourceDescriptorHeap = nullptr;
		ID3D12DescriptorHeap* m_currentSamplerDescriptorHeap = nullptr;
		bool m_descriptorHeapsSet = false;
		bool m_descriptorTablesDirty = false;
		std::string m_descriptorTableBindingError;
        struct PlannedRootDescriptorTable
        {
            // The command buffer retains each source until its GPU work retires.
            const NLS::Render::RHIBindingSet* source = nullptr;
            ID3D12DescriptorHeap* heap = nullptr;
            D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle{};
            bool applied = false;
        };
        std::vector<PlannedRootDescriptorTable> m_plannedRootDescriptorTables;
        struct ActiveRenderPassTransition
		{
			ID3D12Resource* resource = nullptr;
			D3D12_RESOURCE_STATES stateAfterBegin = D3D12_RESOURCE_STATE_COMMON;
			D3D12_RESOURCE_STATES stateAfterEnd = D3D12_RESOURCE_STATE_COMMON;
			NLS::Render::RHITexture* texture = nullptr;
			NLS::Render::ResourceState textureStateAfterEnd = NLS::Render::ResourceState::Unknown;
			NLS::Render::RHISubresourceRange subresourceRange{};
			bool coversWholeTexture = true;
		};
		enum class DebugEventScopeKind : uint8_t
		{
			GpuProfile,
			RenderPass
		};
		struct DebugEventScope
		{
			DebugEventScopeKind kind = DebugEventScopeKind::GpuProfile;
			std::string label;
		};
		std::vector<ActiveRenderPassTransition> m_activeRenderPassTransitions;
		std::unordered_set<const NLS::Render::RHITexture*> m_partialTextureStateDirty;
		std::vector<DebugEventScope> m_debugEventScopeStack;
#endif
		std::shared_ptr<NLS::Render::RHIGraphicsPipeline> m_boundPipeline;
		std::shared_ptr<NLS::Render::RHIComputePipeline> m_boundComputePipeline;
		std::vector<NLS::Render::DX12DescriptorTableDesc> m_boundDescriptorTables;
		std::vector<NLS::Render::DX12PushConstantRootParameterDesc> m_boundPushConstantRootParameters;
		std::vector<std::shared_ptr<NLS::Render::RHITextureView>> m_recordedTextureViewKeepAlive;
		std::vector<std::shared_ptr<NLS::Render::RHIBindingSet>> m_recordedBindingSetKeepAlive;
		std::vector<std::shared_ptr<NLS::Render::RHIGraphicsPipeline>> m_recordedPipelineKeepAlive;
		std::vector<std::shared_ptr<NLS::Render::RHIComputePipeline>> m_recordedComputePipelineKeepAlive;
		std::vector<std::shared_ptr<NLS::Render::RHIBuffer>> m_recordedBufferKeepAlive;
        std::vector<std::shared_ptr<NLS::Render::RHITexture>> m_recordedTextureKeepAlive;
        std::vector<std::shared_ptr<NLS::Render::RHITimestampQuery>> m_recordedQueryKeepAlive;
		struct GpuProfileScopeRecord
		{
			NLS::Base::ProfilerGpuScopeEvent event;
			uint32_t beginQueryIndex = UINT32_MAX;
			uint32_t endQueryIndex = UINT32_MAX;
		};
		struct PendingResolvedGpuSpan
		{
			std::string name;
			std::string threadName;
			uint32_t depth = 0u;
			uint32_t beginQueryIndex = 0u;
			uint32_t endQueryIndex = 0u;
		};
		std::vector<GpuProfileScopeRecord> m_gpuProfileScopeStack;
		std::vector<PendingResolvedGpuSpan> m_pendingResolvedGpuSpans;
		std::string m_currentPassDebugName;
		struct ResolvedGpuBatch
		{
			std::vector<PendingResolvedGpuSpan> spans;
			bool resolveRecorded = false;
			bool signalIssued = false;
			uint64_t fenceValue = 0u;
		};
#if defined(_WIN32)
    public:
        /// @brief Timestamp resources shared by the command pools of one native device queue.
        struct ResolvedGpuQueueState
		{
			Microsoft::WRL::ComPtr<ID3D12QueryHeap> timestampHeap;
			// ResolveQueryData destination: READBACK heap in COPY_DEST state,
			// CPU-mapped for the whole session (read after the fence completes).
			Microsoft::WRL::ComPtr<ID3D12Resource> readbackBuffer;
			Microsoft::WRL::ComPtr<ID3D12Fence> fence;
			void* readbackMapped = nullptr;
			uint32_t nextTimestampQueryIndex = 0u;
			uint64_t timestampFrequency = 0u;
			uint64_t fenceCounter = 0u;
			bool failed = false;
			std::unordered_set<uint32_t> inFlightTimestampQueries;
			std::deque<ResolvedGpuBatch> batches;
			std::mutex mutex;
		};

    private:
        std::shared_ptr<ResolvedGpuQueueState> m_resolvedQueueState;
#endif
#if defined(_WIN32)
		bool m_bindingComputePipeline = false;
#endif
	};

	class NativeDX12CommandPool final : public NLS::Render::RHICommandPool
	{
	public:
#if defined(_WIN32)
        NativeDX12CommandPool(
            ID3D12Device* device,
            ID3D12CommandQueue* queue,
            NLS::Render::QueueType queueType,
            D3D12_COMMAND_LIST_TYPE commandListType,
            std::shared_ptr<NativeDX12CommandBuffer::ResolvedGpuQueueState> queueState,
            const std::string& debugName);
#else
		NativeDX12CommandPool(
			ID3D12Device* device,
			ID3D12CommandQueue* queue,
			NLS::Render::QueueType queueType,
			int commandListType,
			const std::string& debugName);
#endif

		std::string_view GetDebugName() const override;
		NLS::Render::QueueType GetQueueType() const override;
		std::shared_ptr<NLS::Render::RHICommandBuffer> CreateCommandBuffer(std::string debugName) override;
		std::shared_ptr<NLS::Render::RHICommandBuffer> CreateChildCommandBuffer(std::string debugName) override;
		void Reset() override;

	private:
		ID3D12Device* m_device = nullptr;
		ID3D12CommandQueue* m_queue = nullptr;
		NLS::Render::QueueType m_queueType = NLS::Render::QueueType::Graphics;
#if defined(_WIN32)
		D3D12_COMMAND_LIST_TYPE m_commandListType = D3D12_COMMAND_LIST_TYPE_DIRECT;
        std::shared_ptr<NativeDX12CommandBuffer::ResolvedGpuQueueState> m_resolvedQueueState;
#else
		int m_commandListType = 0;
#endif
		std::string m_debugName;
	};
}
