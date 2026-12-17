#include "Rendering/Context/RhiCommandListRecorder.h"
#include "Rendering/Resources/IndexedObjectDataShaderSupport.h"

#include <cstring>
#include <array>
#include <stdexcept>

namespace NLS::Render
{
    namespace
    {
        void RequireSuccess(const RHICommandRecordingResult& result)
        {
            if (!result.Succeeded())
                throw std::runtime_error(result.message.empty() ? "Native RHI recording failed" : result.message);
        }
    }

    RhiCommandListRecorder::RhiCommandListRecorder(
        RhiCommandList& list, RHICommandBuffer& nativeBuffer,
        std::shared_ptr<ResourceStateTracker> tracker, QueueReleaseFunction queueRelease,
        PreviousStateResolver previousStates)
        : m_list(list), m_nativeBuffer(nativeBuffer), m_tracker(std::move(tracker)),
          m_queueRelease(std::move(queueRelease)), m_previousStates(std::move(previousStates))
    {
    }

    std::string_view RhiCommandListRecorder::GetDebugName() const { return m_list.GetDebugName(); }
    void RhiCommandListRecorder::Begin() { m_recording = m_list.IsRecording(); }
    void RhiCommandListRecorder::End() { m_recording = false; m_list.Close(); }
    void RhiCommandListRecorder::Reset() { throw std::logic_error("Deferred RHI lists cannot be reset"); }
    bool RhiCommandListRecorder::IsRecording() const { return m_recording; }
    NativeHandle RhiCommandListRecorder::GetNativeCommandBuffer() const { return {}; }

    void RhiCommandListRecorder::BeginGpuProfileScope(std::string_view name, std::string_view sourceFunction)
    {
        Record("BeginGpuProfileScope", [name = std::string(name), function = std::string(sourceFunction)](auto& buffer)
        {
            buffer.BeginGpuProfileScope(name, function);
        });
    }
    void RhiCommandListRecorder::EndGpuProfileScope()
    {
        Record("EndGpuProfileScope", [](auto& buffer) { buffer.EndGpuProfileScope(); });
    }
    void RhiCommandListRecorder::BeginRenderPass(const RHIRenderPassDesc& desc)
    {
        if (!desc.attachmentsRequireExternalStateTransitions)
            throw std::logic_error("Deferred render passes require ordered attachment transitions");
        Record("BeginRenderPass", [desc](auto& buffer) { buffer.BeginRenderPass(desc); });
        m_canPrependQueueRelease = false;
    }
    void RhiCommandListRecorder::EndRenderPass()
    {
        Record("EndRenderPass", [](auto& buffer) { buffer.EndRenderPass(); });
    }
    void RhiCommandListRecorder::SetViewport(const RHIViewport& viewport)
    {
        Record("SetViewport", [viewport](auto& buffer) { buffer.SetViewport(viewport); });
    }
    void RhiCommandListRecorder::SetScissor(const RHIRect2D& rect)
    {
        Record("SetScissor", [rect](auto& buffer) { buffer.SetScissor(rect); });
    }
    void RhiCommandListRecorder::BindGraphicsPipeline(const std::shared_ptr<RHIGraphicsPipeline>& pipeline)
    {
        Record("BindGraphicsPipeline", [pipeline](auto& buffer) { buffer.BindGraphicsPipeline(pipeline); });
    }
    void RhiCommandListRecorder::BindComputePipeline(const std::shared_ptr<RHIComputePipeline>& pipeline)
    {
        Record("BindComputePipeline", [pipeline](auto& buffer) { buffer.BindComputePipeline(pipeline); });
    }
    void RhiCommandListRecorder::BindBindingSet(uint32_t index, const std::shared_ptr<RHIBindingSet>& bindingSet)
    {
        Record("BindBindingSet", [index, bindingSet](auto& buffer) { buffer.BindBindingSet(index, bindingSet); });
    }
    void RhiCommandListRecorder::PushConstants(ShaderStageMask stages, uint32_t offset, uint32_t size, const void* data)
    {
        if (size != 0u && data == nullptr)
            throw std::invalid_argument("Push constants require owned input data");
        if (size <= 64u)
        {
            std::array<std::byte, 64u> bytes{};
            if (size != 0u) std::memcpy(bytes.data(), data, size);
            Record("PushConstants", [stages, offset, size, bytes](auto& buffer)
            { buffer.PushConstants(stages, offset, size, bytes.data()); });
            return;
        }
        std::vector<std::byte> bytes(size);
        if (size != 0u)
            std::memcpy(bytes.data(), data, size);
        Record("PushConstants", [stages, offset, bytes = std::move(bytes)](auto& buffer)
        {
            buffer.PushConstants(stages, offset, static_cast<uint32_t>(bytes.size()), bytes.data());
        });
    }
    void RhiCommandListRecorder::BindVertexBuffer(uint32_t slot, const RHIVertexBufferView& view)
    {
        Record("BindVertexBuffer", [slot, view](auto& buffer) { buffer.BindVertexBuffer(slot, view); });
    }
    void RhiCommandListRecorder::BindIndexBuffer(const RHIIndexBufferView& view)
    {
        Record("BindIndexBuffer", [view](auto& buffer) { buffer.BindIndexBuffer(view); });
    }
    void RhiCommandListRecorder::Draw(uint32_t vertices, uint32_t instances, uint32_t firstVertex, uint32_t firstInstance)
    {
        Record("Draw", [vertices, instances, firstVertex, firstInstance](auto& buffer)
        {
            RequireSuccess(buffer.DrawChecked(vertices, instances, firstVertex, firstInstance));
        });
        m_canPrependQueueRelease = false;
    }
    void RhiCommandListRecorder::DrawIndexed(uint32_t indices, uint32_t instances, uint32_t firstIndex,
        int32_t vertexOffset, uint32_t firstInstance)
    {
        Record("DrawIndexed", [indices, instances, firstIndex, vertexOffset, firstInstance](auto& buffer)
        {
            RequireSuccess(buffer.DrawIndexedChecked(indices, instances, firstIndex, vertexOffset, firstInstance));
        });
        m_canPrependQueueRelease = false;
    }
    RHICommandRecordingResult RhiMeshDraw::Execute(RHICommandBuffer& target) const
    {
        target.PushConstants(kIndexedObjectDataPushConstantStageMask, 0u, kIndexedObjectDataPushConstantSize, &constants);
        target.BindVertexBuffer(0u, vertices);
        if (!indices.buffer)
            return target.DrawChecked(elementCount, instanceCount, firstVertex, 0u);
        target.BindIndexBuffer(indices);
        return target.DrawIndexedChecked(elementCount, instanceCount, 0u, 0, 0u);
    }

    void RhiCommandListRecorder::RecordMeshDraw(const RhiMeshDraw& draw)
    {
        Record(draw.indices.buffer ? "DrawIndexed" : "Draw", [draw](RHICommandBuffer& target)
               { RequireSuccess(draw.Execute(target)); });
        m_canPrependQueueRelease = false;
    }

    void RhiCommandListRecorder::Dispatch(uint32_t x, uint32_t y, uint32_t z)
    {
        Record("Dispatch", [x, y, z](auto& buffer) { buffer.Dispatch(x, y, z); });
        m_canPrependQueueRelease = false;
    }
    void RhiCommandListRecorder::CopyBuffer(const std::shared_ptr<RHIBuffer>& source,
        const std::shared_ptr<RHIBuffer>& destination, const RHIBufferCopyRegion& region)
    {
        Record("CopyBuffer", [source, destination, region](auto& buffer) { buffer.CopyBuffer(source, destination, region); });
        m_canPrependQueueRelease = false;
    }

    RHICommandRecordingResult RhiCommandListRecorder::DrawIndirect(const std::shared_ptr<RHIBuffer>& arguments, uint64_t offset)
    {
        if (!m_recording) return {RHICommandRecordingStatusCode::InvalidArgument,"Indirect draw requires a recording list"};
        const auto valid = ValidateIndirectArguments(arguments,offset,sizeof(RHIDrawIndirectArguments));
        if (!valid.Succeeded()) return valid;
        Record("DrawIndirect",[arguments,offset](auto& buffer) { RequireSuccess(buffer.DrawIndirect(arguments,offset)); });
        m_canPrependQueueRelease = false; return {};
    }

    RHICommandRecordingResult RhiCommandListRecorder::DrawIndexedIndirect(const std::shared_ptr<RHIBuffer>& arguments, uint64_t offset)
    {
        if (!m_recording) return {RHICommandRecordingStatusCode::InvalidArgument,"Indexed indirect draw requires a recording list"};
        const auto valid = ValidateIndirectArguments(arguments,offset,sizeof(RHIDrawIndexedIndirectArguments));
        if (!valid.Succeeded()) return valid;
        Record("DrawIndexedIndirect",[arguments,offset](auto& buffer) { RequireSuccess(buffer.DrawIndexedIndirect(arguments,offset)); });
        m_canPrependQueueRelease = false; return {};
    }

    RHICommandRecordingResult RhiCommandListRecorder::DispatchIndirect(const std::shared_ptr<RHIBuffer>& arguments, uint64_t offset)
    {
        if (!m_recording) return {RHICommandRecordingStatusCode::InvalidArgument,"Indirect dispatch requires a recording list"};
        const auto valid = ValidateIndirectArguments(arguments,offset,sizeof(RHIDispatchIndirectArguments));
        if (!valid.Succeeded()) return valid;
        Record("DispatchIndirect",[arguments,offset](auto& buffer) { RequireSuccess(buffer.DispatchIndirect(arguments,offset)); });
        m_canPrependQueueRelease = false; return {};
    }
    RHICommandRecordingResult RhiCommandListRecorder::WriteTimestamp(const std::shared_ptr<RHITimestampQuery>& query, uint32_t index)
    {
        if (!m_recording || !query || index > 1)
            return {RHICommandRecordingStatusCode::InvalidArgument, "Invalid GPU timestamp recording request"};
        Record("WriteTimestamp", [query,index](auto& buffer) { RequireSuccess(buffer.WriteTimestamp(query,index)); });
        m_canPrependQueueRelease = false;
        return {};
    }
    void RhiCommandListRecorder::CopyBufferToTexture(const RHIBufferToTextureCopyDesc& desc)
    {
        Record("CopyBufferToTexture", [desc](auto& buffer) { buffer.CopyBufferToTexture(desc); });
        m_canPrependQueueRelease = false;
    }
    void RhiCommandListRecorder::CopyTexture(const RHITextureCopyDesc& desc)
    {
        Record("CopyTexture", [desc](auto& buffer) { buffer.CopyTexture(desc); });
        m_canPrependQueueRelease = false;
    }
    RHIBarrierDesc RhiCommandListRecorder::FilterBarrierDesc(const RHIBarrierDesc& barrier) const
    {
        auto requested = barrier;
        if (m_previousStates)
            m_previousStates(requested);
        if (m_tracker != nullptr)
        {
            for (auto& transition : requested.bufferBarriers)
                if (m_tracker->GetBufferState(transition.buffer).has_value())
                    transition.before = ResourceState::Unknown;
            for (auto& transition : requested.textureBarriers)
                if (m_tracker->GetTextureState(transition.texture, transition.subresourceRange).has_value())
                    transition.before = ResourceState::Unknown;
        }
        auto resolved = m_tracker != nullptr
            ? m_tracker->BuildTransitionBarriers(requested.bufferBarriers, requested.textureBarriers)
            : requested;
        for (auto& transition : resolved.bufferBarriers)
            if (transition.buffer != nullptr && transition.before == ResourceState::Unknown)
                transition.before = transition.buffer->GetState();
        for (auto& transition : resolved.textureBarriers)
            if (transition.texture != nullptr && transition.before == ResourceState::Unknown)
                transition.before = transition.texture->GetState();
        return m_nativeBuffer.FilterBarrierDesc(resolved);
    }
    RHICommandRecordingResult RhiCommandListRecorder::BarrierChecked(const RHIBarrierDesc& barrier)
    {
        if (!m_recording)
            return { RHICommandRecordingStatusCode::InvalidArgument, "Deferred barrier requires a recording list" };
        auto resolved = FilterBarrierDesc(barrier);
        if (resolved.bufferBarriers.empty() && resolved.textureBarriers.empty())
            return {};
        const auto release = m_nativeBuffer.BuildQueueReleaseBarriers(resolved);
        if (!release.bufferBarriers.empty() || !release.textureBarriers.empty())
        {
            if (!m_canPrependQueueRelease)
                return { RHICommandRecordingStatusCode::InvalidArgument,
                    "Graphics queue release must precede GPU commands; split the RHI command list" };
            if (!m_queueRelease || m_tracker == nullptr)
                return { RHICommandRecordingStatusCode::InvalidArgument,
                    "RHI queue transition requires an ordered Graphics release list" };
            const auto result = m_queueRelease(release);
            if (!result.Succeeded())
                return result;
            resolved = FilterBarrierDesc(barrier);
        }
        resolved.statesAreExplicit = true;
        if (!m_list.RecordBarrier(resolved))
            return { RHICommandRecordingStatusCode::InvalidArgument, "Cannot record a closed RHI barrier" };
        if (m_tracker != nullptr)
            m_tracker->Commit(resolved);
        return {};
    }
    void RhiCommandListRecorder::Barrier(const RHIBarrierDesc& barrier)
    {
        RequireSuccess(BarrierChecked(barrier));
    }
}
