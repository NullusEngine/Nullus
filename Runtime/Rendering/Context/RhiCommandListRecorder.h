#pragma once

#include <stdexcept>

#include "Rendering/Context/RhiCommandList.h"
#include "Rendering/Data/DrawableObjectDescriptor.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/RHI/Utils/ResourceStateTracker/ResourceStateTracker.h"

namespace NLS::Render
{
/** @brief Buffer views and object constants for one direct mesh draw. */
struct NLS_RENDER_API RhiMeshDraw
{
    ObjectDrawConstants constants;
    RHIVertexBufferView vertices;
    RHIIndexBufferView indices;
    uint32_t elementCount = 0u;
    uint32_t instanceCount = 0u;
    uint32_t firstVertex = 0u;

    /**
     * @brief Binds the captured mesh data and issues the draw on the supplied buffer.
     * @param target Native command buffer inside the render pass.
     * @return The backend's recording result.
     */
    [[nodiscard]] RHICommandRecordingResult Execute(RHICommandBuffer& target) const;
};
    // Records owned command arguments and plans barriers on the ordered producer.
    // The native command buffer is only used for backend state planning here.
    class NLS_RENDER_API RhiCommandListRecorder final : public RHICommandBuffer
    {
    public:
        using QueueReleaseFunction = std::function<RHICommandRecordingResult(const RHIBarrierDesc&)>;
        using PreviousStateResolver = std::function<void(RHIBarrierDesc&)>;

        RhiCommandListRecorder(
            RhiCommandList& list,
            RHICommandBuffer& nativeBuffer,
            std::shared_ptr<ResourceStateTracker> tracker,
            QueueReleaseFunction queueRelease = {},
            PreviousStateResolver previousStates = {});

        std::string_view GetDebugName() const override;
        void Begin() override;
        void End() override;
        void Reset() override;
        bool IsRecording() const override;
        NativeHandle GetNativeCommandBuffer() const override;
        void BeginGpuProfileScope(std::string_view name, std::string_view sourceFunction) override;
        void EndGpuProfileScope() override;
        void BeginRenderPass(const RHIRenderPassDesc& desc) override;
        void EndRenderPass() override;
        void SetViewport(const RHIViewport& viewport) override;
        void SetScissor(const RHIRect2D& rect) override;
        void BindGraphicsPipeline(const std::shared_ptr<RHIGraphicsPipeline>& pipeline) override;
        void BindComputePipeline(const std::shared_ptr<RHIComputePipeline>& pipeline) override;
        void BindBindingSet(uint32_t index, const std::shared_ptr<RHIBindingSet>& bindingSet) override;
        void PushConstants(ShaderStageMask stages, uint32_t offset, uint32_t size, const void* data) override;
        void BindVertexBuffer(uint32_t slot, const RHIVertexBufferView& view) override;
        void BindIndexBuffer(const RHIIndexBufferView& view) override;
        void Draw(uint32_t vertices, uint32_t instances, uint32_t firstVertex, uint32_t firstInstance) override;
        void DrawIndexed(uint32_t indices, uint32_t instances, uint32_t firstIndex,
            int32_t vertexOffset, uint32_t firstInstance) override;
        /**
         * @brief Records the mesh and its constants as a single owned draw.
         * @param draw Mesh inputs whose buffers must survive until translation.
         */
        void RecordMeshDraw(const RhiMeshDraw& draw);
        void Dispatch(uint32_t x, uint32_t y, uint32_t z) override;
        RHICommandRecordingResult DrawIndirect(const std::shared_ptr<RHIBuffer>& arguments, uint64_t offset = 0) override;
        RHICommandRecordingResult DrawIndexedIndirect(const std::shared_ptr<RHIBuffer>& arguments, uint64_t offset = 0) override;
        RHICommandRecordingResult DispatchIndirect(const std::shared_ptr<RHIBuffer>& arguments, uint64_t offset = 0) override;
        RHICommandRecordingResult WriteTimestamp(const std::shared_ptr<RHITimestampQuery>& query, uint32_t index) override;
        void CopyBuffer(const std::shared_ptr<RHIBuffer>& source,
            const std::shared_ptr<RHIBuffer>& destination, const RHIBufferCopyRegion& region) override;
        void CopyBufferToTexture(const RHIBufferToTextureCopyDesc& desc) override;
        void CopyTexture(const RHITextureCopyDesc& desc) override;
        RHIBarrierDesc FilterBarrierDesc(const RHIBarrierDesc& barrier) const override;
        RHICommandRecordingResult BarrierChecked(const RHIBarrierDesc& barrier) override;
        void Barrier(const RHIBarrierDesc& barrier) override;

        /**
         * @brief Runs a diagnostic annotation immediately after its deferred command translates.
         * @param annotate Metadata writer owning all data needed by the translation thread.
         */
        void RecordFrameDebugAnnotation(std::function<void()> annotate)
        {
            Record("FrameDebugAnnotation", [annotate = std::move(annotate)](RHICommandBuffer&)
                   { annotate(); });
        }

    private:
        template <typename Body>
        void Record(std::string_view name, Body&& body)
        {
            if (!m_recording || !m_list.RecordOwned(name, std::forward<Body>(body)))
                throw std::logic_error("Cannot record into a closed RHI command list");
        }
        RhiCommandList& m_list;
        RHICommandBuffer& m_nativeBuffer;
        std::shared_ptr<ResourceStateTracker> m_tracker;
        QueueReleaseFunction m_queueRelease;
        PreviousStateResolver m_previousStates;
        bool m_recording = false;
        bool m_canPrependQueueRelease = true;
    };
}
