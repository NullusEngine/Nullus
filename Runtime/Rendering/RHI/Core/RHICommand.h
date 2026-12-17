#pragma once
#include "Rendering/RHI/Core/RHITimestampQuery.h"

#include <algorithm>
#include <string>
#include <utility>

#include "Rendering/RHI/Core/RHIPipeline.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/RHI/Core/RHISync.h"

namespace NLS::Render
{
    struct RHIIndexBufferView;
    struct RHIVertexBufferView;

    enum class NLS_RENDER_API RHICommandListLifecycleState : uint8_t
    {
        Available = 0,
        Recording,
        Closed,
        Submitted,
        Retired
    };

    enum class NLS_RENDER_API RHICommandListCommandKind : uint8_t
    {
        Unknown = 0,
        Draw,
        DrawIndexed,
        Dispatch,
        Copy,
        Barrier,
        BeginRenderPass,
        EndRenderPass,
        ExecuteChildCommandBuffer,
        BindPipeline,
        BindResources
    };

    enum class NLS_RENDER_API RHICommandListDependencyPolicy : uint8_t
    {
        None = 0,
        Previous,
        LastGraphics,
        LastCompute
    };

    struct NLS_RENDER_API RHICommandListCommandMetadata
    {
        RHICommandListCommandKind kind = RHICommandListCommandKind::Unknown;
        uint64_t visibleDrawCount = 0u;
    };

    struct NLS_RENDER_API RHICommandListChildSubmissionMetadata
    {
        std::string debugName;
        QueueType queueType = QueueType::Graphics;
        RHICommandListLifecycleState lifecycleState = RHICommandListLifecycleState::Available;
        RHICommandListDependencyPolicy dependencyPolicy = RHICommandListDependencyPolicy::Previous;
        uint64_t submitOrder = 0u;
        uint64_t commandCount = 0u;
        uint64_t visibleDrawCount = 0u;
    };

    struct NLS_RENDER_API RHICommandListSubmissionMetadata
    {
        std::string debugName;
        QueueType queueType = QueueType::Graphics;
        RHICommandListLifecycleState lifecycleState = RHICommandListLifecycleState::Available;
        RHICommandListDependencyPolicy dependencyPolicy = RHICommandListDependencyPolicy::Previous;
        uint64_t submitOrder = 0u;
        uint64_t commandCount = 0u;
        uint64_t visibleDrawCount = 0u;
        std::vector<RHICommandListCommandMetadata> commands;
        std::vector<RHICommandListChildSubmissionMetadata> childSubmissions;

        bool IsSubmittable() const
        {
            return lifecycleState == RHICommandListLifecycleState::Closed;
        }

        bool HasVisibleWork() const
        {
            if (visibleDrawCount > 0u)
                return true;

            return std::any_of(
                childSubmissions.begin(),
                childSubmissions.end(),
                [](const RHICommandListChildSubmissionMetadata& child)
                {
                    return child.visibleDrawCount > 0u;
                });
        }

        void Close()
        {
            lifecycleState = RHICommandListLifecycleState::Closed;
        }

        void MarkSubmitted()
        {
            lifecycleState = RHICommandListLifecycleState::Submitted;
        }

        void MarkRetired()
        {
            lifecycleState = RHICommandListLifecycleState::Retired;
        }

        void RecordCommand(
            const RHICommandListCommandKind kind,
            const uint64_t recordedVisibleDrawCount = 0u)
        {
            commands.push_back({ kind, recordedVisibleDrawCount });
            commandCount = static_cast<uint64_t>(commands.size()) +
                static_cast<uint64_t>(childSubmissions.size());
            visibleDrawCount += recordedVisibleDrawCount;
        }

        void QueueChildSubmission(const RHICommandListSubmissionMetadata& child)
        {
            RHICommandListChildSubmissionMetadata childMetadata;
            childMetadata.debugName = child.debugName;
            childMetadata.queueType = child.queueType;
            childMetadata.lifecycleState = child.lifecycleState;
            childMetadata.dependencyPolicy = child.dependencyPolicy;
            childMetadata.submitOrder = static_cast<uint64_t>(childSubmissions.size());
            childMetadata.commandCount = child.commandCount;
            childMetadata.visibleDrawCount = child.visibleDrawCount;
            childSubmissions.push_back(std::move(childMetadata));
            commandCount = static_cast<uint64_t>(commands.size()) +
                static_cast<uint64_t>(childSubmissions.size());
            visibleDrawCount += child.visibleDrawCount;
        }
    };

    struct NLS_RENDER_API RHIViewport
    {
        float x = 0.0f;
        float y = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
        float minDepth = 0.0f;
        float maxDepth = 1.0f;
    };

    struct NLS_RENDER_API RHIRect2D
    {
        int32_t x = 0;
        int32_t y = 0;
        uint32_t width = 0;
        uint32_t height = 0;
    };

    struct NLS_RENDER_API RHIColorClearValue
    {
        float r = 0.0f;
        float g = 0.0f;
        float b = 0.0f;
        float a = 1.0f;
    };

    inline constexpr RHIColorClearValue kDefaultOpaqueColorClearValue{};

    struct NLS_RENDER_API RHIDepthStencilClearValue
    {
        float depth = 1.0f;
        uint32_t stencil = 0;
    };

    struct NLS_RENDER_API RHIRenderPassColorAttachmentDesc
    {
        std::shared_ptr<class RHITextureView> view;
        LoadOp loadOp = LoadOp::Clear;
        StoreOp storeOp = StoreOp::Store;
        RHIColorClearValue clearValue{};
    };

    struct NLS_RENDER_API RHIRenderPassDepthStencilAttachmentDesc
    {
        std::shared_ptr<class RHITextureView> view;
        LoadOp depthLoadOp = LoadOp::Clear;
        StoreOp depthStoreOp = StoreOp::Store;
        LoadOp stencilLoadOp = LoadOp::DontCare;
        StoreOp stencilStoreOp = StoreOp::DontCare;
        RHIDepthStencilClearValue clearValue{};
        bool readOnlyDepthStencil = false;
    };

    struct NLS_RENDER_API RHIRenderPassDesc
    {
        std::vector<RHIRenderPassColorAttachmentDesc> colorAttachments;
        std::optional<RHIRenderPassDepthStencilAttachmentDesc> depthStencilAttachment;
        RHIRect2D renderArea{};
        std::string debugName;
        bool attachmentsRequireExternalStateTransitions = false;
    };

    struct NLS_RENDER_API RHIBufferCopyRegion
    {
        uint64_t srcOffset = 0;
        uint64_t dstOffset = 0;
        uint64_t size = 0;
    };

    struct NLS_RENDER_API RHIBufferToTextureCopyDesc
    {
        std::shared_ptr<class RHIBuffer> source;
        std::shared_ptr<class RHITexture> destination;
        uint64_t bufferOffset = 0;
        uint32_t mipLevel = 0;
        uint32_t arrayLayer = 0;
        RHIOffset3D textureOffset{};
        RHIExtent3D extent{};
        uint32_t rowPitch = 0;
        uint32_t slicePitch = 0;
    };

    struct NLS_RENDER_API RHITextureCopyDesc
    {
        std::shared_ptr<class RHITexture> source;
        std::shared_ptr<class RHITexture> destination;
        RHISubresourceRange sourceRange{};
        RHISubresourceRange destinationRange{};
        RHIOffset3D sourceOffset{};
        RHIOffset3D destinationOffset{};
        RHIExtent3D extent{};
    };

    struct NLS_RENDER_API RHIBufferBarrier
    {
        std::shared_ptr<class RHIBuffer> buffer;
        ResourceState before = ResourceState::Unknown;
        ResourceState after = ResourceState::Unknown;
        PipelineStageMask sourceStageMask = PipelineStageMask::AllCommands;
        PipelineStageMask destinationStageMask = PipelineStageMask::AllCommands;
        AccessMask sourceAccessMask = AccessMask::MemoryRead | AccessMask::MemoryWrite;
        AccessMask destinationAccessMask = AccessMask::MemoryRead | AccessMask::MemoryWrite;
    };

    struct NLS_RENDER_API RHITextureBarrier
    {
        std::shared_ptr<class RHITexture> texture;
        ResourceState before = ResourceState::Unknown;
        ResourceState after = ResourceState::Unknown;
        RHISubresourceRange subresourceRange{};
        PipelineStageMask sourceStageMask = PipelineStageMask::AllCommands;
        PipelineStageMask destinationStageMask = PipelineStageMask::AllCommands;
        AccessMask sourceAccessMask = AccessMask::MemoryRead | AccessMask::MemoryWrite;
        AccessMask destinationAccessMask = AccessMask::MemoryRead | AccessMask::MemoryWrite;
    };

    struct NLS_RENDER_API RHIBarrierDesc
    {
        std::vector<RHIBufferBarrier> bufferBarriers;
        std::vector<RHITextureBarrier> textureBarriers;
        // Ordered preparation resolved these states; translation must not consult
        // or modify the device's shared logical resource state.
        bool statesAreExplicit = false;
    };

    enum class NLS_RENDER_API RHICommandRecordingStatusCode : uint8_t
    {
        Success,
        InvalidArgument,
        BackendFailure
    };

    struct NLS_RENDER_API RHICommandRecordingResult
    {
        RHICommandRecordingStatusCode code = RHICommandRecordingStatusCode::Success;
        std::string message;

        bool Succeeded() const { return code == RHICommandRecordingStatusCode::Success; }
    };

    // Layouts match D3D12, Vulkan and Metal indirect argument buffers.
    struct RHIDrawIndirectArguments
    {
        uint32_t vertexCount, instanceCount, firstVertex, firstInstance;
    };
    struct RHIDrawIndexedIndirectArguments
    {
        uint32_t indexCount, instanceCount, firstIndex;
        int32_t vertexOffset;
        uint32_t firstInstance;
    };
    struct RHIDispatchIndirectArguments { uint32_t groupCountX, groupCountY, groupCountZ; };
    static_assert(sizeof(RHIDrawIndirectArguments) == 16);
    static_assert(sizeof(RHIDrawIndexedIndirectArguments) == 20);
    static_assert(sizeof(RHIDispatchIndirectArguments) == 12);

    inline RHICommandRecordingResult ValidateIndirectArguments(
        const std::shared_ptr<RHIBuffer>& buffer, uint64_t offset, uint32_t argumentBytes)
    {
        if (!buffer || !HasBufferUsage(buffer->GetDesc().usage,BufferUsageFlags::Indirect) || offset%4 != 0 ||
            offset > buffer->GetDesc().size || argumentBytes > buffer->GetDesc().size-offset)
            return {RHICommandRecordingStatusCode::InvalidArgument,"Indirect arguments require Indirect usage, four-byte alignment and a complete argument range"};
        return {};
    }

    class NLS_RENDER_API RHICommandBuffer : public RHIObject
    {
    public:
        virtual void Begin() = 0;
        virtual void End() = 0;
        virtual void Reset() = 0;
        /**
         * Discards recorded work and releases backend references retained by the command buffer.
         * Call only after submitted work using this buffer has completed.
         */
        virtual void ResetAndReleaseReferences() { Reset(); }
        virtual bool IsRecording() const = 0;
        // Returns the native command buffer handle (e.g., ID3D12GraphicsCommandList for DX12)
        virtual NativeHandle GetNativeCommandBuffer() const = 0;
        virtual void BeginGpuProfileScope(std::string_view name, std::string_view sourceFunction) {}
        virtual void EndGpuProfileScope() {}

        virtual void BeginRenderPass(const RHIRenderPassDesc& desc) = 0;
        virtual void EndRenderPass() = 0;
        virtual void SetViewport(const RHIViewport& viewport) = 0;
        virtual void SetScissor(const RHIRect2D& rect) = 0;
        virtual void BindGraphicsPipeline(const std::shared_ptr<RHIGraphicsPipeline>& pipeline) = 0;
        virtual void BindComputePipeline(const std::shared_ptr<RHIComputePipeline>& pipeline) = 0;
        virtual void BindBindingSet(uint32_t setIndex, const std::shared_ptr<RHIBindingSet>& bindingSet) = 0;
        virtual void PushConstants(ShaderStageMask stageMask, uint32_t offset, uint32_t size, const void* data) = 0;
        virtual void BindVertexBuffer(uint32_t slot, const RHIVertexBufferView& view) = 0;
        virtual void BindIndexBuffer(const RHIIndexBufferView& view) = 0;
        virtual void Draw(uint32_t vertexCount, uint32_t instanceCount = 1, uint32_t firstVertex = 0, uint32_t firstInstance = 0) = 0;
        virtual void DrawIndexed(uint32_t indexCount, uint32_t instanceCount = 1, uint32_t firstIndex = 0, int32_t vertexOffset = 0, uint32_t firstInstance = 0) = 0;
        virtual RHICommandRecordingResult DrawChecked(
            uint32_t vertexCount,
            uint32_t instanceCount = 1,
            uint32_t firstVertex = 0,
            uint32_t firstInstance = 0)
        {
            Draw(vertexCount, instanceCount, firstVertex, firstInstance);
            return {};
        }
        virtual RHICommandRecordingResult DrawIndexedChecked(
            uint32_t indexCount,
            uint32_t instanceCount = 1,
            uint32_t firstIndex = 0,
            int32_t vertexOffset = 0,
            uint32_t firstInstance = 0)
        {
            DrawIndexed(indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
            return {};
        }
        virtual void Dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) = 0;
        virtual RHICommandRecordingResult WriteTimestamp(const std::shared_ptr<RHITimestampQuery>& query, uint32_t index)
        { return {RHICommandRecordingStatusCode::BackendFailure, "GPU timestamps are unavailable on this command buffer"}; }
        // One GPU-authored command; callers transition arguments to IndirectArgument first.
        // Nonzero firstInstance requires the IndirectFirstInstance device feature.
        virtual RHICommandRecordingResult DrawIndirect(const std::shared_ptr<RHIBuffer>& arguments, uint64_t offset = 0)
        {
            return {RHICommandRecordingStatusCode::BackendFailure,"Indirect draws are unavailable on this command buffer"};
        }
        virtual RHICommandRecordingResult DrawIndexedIndirect(const std::shared_ptr<RHIBuffer>& arguments, uint64_t offset = 0)
        {
            return {RHICommandRecordingStatusCode::BackendFailure,"Indexed indirect draws are unavailable on this command buffer"};
        }
        virtual RHICommandRecordingResult DispatchIndirect(const std::shared_ptr<RHIBuffer>& arguments, uint64_t offset = 0)
        {
            return {RHICommandRecordingStatusCode::BackendFailure,"Indirect dispatch is unavailable on this command buffer"};
        }
        virtual void CopyBuffer(const std::shared_ptr<RHIBuffer>& source, const std::shared_ptr<RHIBuffer>& destination, const RHIBufferCopyRegion& region) = 0;
        virtual void CopyBufferToTexture(const RHIBufferToTextureCopyDesc& desc) = 0;
        virtual void CopyTexture(const RHITextureCopyDesc& desc) = 0;
        virtual RHIBarrierDesc FilterBarrierDesc(const RHIBarrierDesc& barrier) const
        {
            return barrier;
        }
        // States unavailable on this queue must first transition on Graphics.
        virtual RHIBarrierDesc BuildQueueReleaseBarriers(const RHIBarrierDesc& barrier) const
        {
            return {};
        }
        virtual void CommitResourceStates(const RHIBarrierDesc& barrier) {}
        virtual bool IsClosedForSubmission() const { return true; }
        virtual RHICommandRecordingResult BarrierChecked(const RHIBarrierDesc& barrier)
        {
            Barrier(barrier);
            return {};
        }
        virtual void Barrier(const RHIBarrierDesc& barrier) = 0;
        virtual bool IsChildCommandBuffer() const { return false; }
        virtual bool CanExecuteChildCommandBuffers() const { return false; }
        virtual RHICommandRecordingResult ExecuteChildCommandBuffer(
            const std::shared_ptr<RHICommandBuffer>& childCommandBuffer)
        {
            (void)childCommandBuffer;
            return {
                RHICommandRecordingStatusCode::InvalidArgument,
                "RHI command buffer does not support child command buffer execution"
            };
        }
    };

    class NLS_RENDER_API RHICommandPool : public RHIObject
    {
    public:
        virtual QueueType GetQueueType() const = 0;
        virtual std::shared_ptr<RHICommandBuffer> CreateCommandBuffer(std::string debugName = {}) = 0;
        virtual std::shared_ptr<RHICommandBuffer> CreateChildCommandBuffer(std::string debugName = {})
        {
            (void)debugName;
            return nullptr;
        }
        virtual void Reset() = 0;
    };
}
