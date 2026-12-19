#include "Rendering/RHI/Utils/UploadContext/UploadContext.h"
#include "Rendering/RHI/Utils/UploadContext/TextureUploadStaging.h"

#include <algorithm>
#include <deque>
#include <numeric>
#include <mutex>
#include <cstring>
#include <vector>

#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/RHI/Utils/UploadContext/TextureUploadRegion.h"

namespace NLS::Render
{
    namespace
    {
        class CompletedUploadToken final : public RHICompletionToken
        {
        public:
            explicit CompletedUploadToken(RHICompletionStatus status)
                : m_status(std::move(status))
            {
            }

            std::string_view GetDebugName() const override { return "CompletedUploadToken"; }
            RHICompletionStatus Poll() override { return m_status; }
            bool IsComplete() override { return true; }
            RHICompletionStatus GetStatus() override { return m_status; }
            RHICompletionStatus Wait(uint64_t = 0) override { return m_status; }

        private:
            RHICompletionStatus m_status;
        };

        class FenceBackedUploadToken final : public RHICompletionToken
        {
        public:
            FenceBackedUploadToken(std::shared_ptr<RHIFence> fence, std::string debugName)
                : m_fence(std::move(fence))
                , m_debugName(std::move(debugName))
            {
            }

            std::string_view GetDebugName() const override { return m_debugName; }
            RHICompletionStatus Poll() override
            {
                if (m_fence == nullptr)
                    return { RHICompletionStatusCode::Failed, m_debugName + ": missing upload completion fence" };
                if (!m_fence->IsSignaled())
                    return { RHICompletionStatusCode::Pending, m_debugName + ": waiting for upload fence" };
                return { RHICompletionStatusCode::Success, m_debugName + ": upload fence signaled" };
            }

            RHICompletionStatus Wait(uint64_t timeoutNanoseconds = 0) override
            {
                if (m_fence == nullptr)
                    return { RHICompletionStatusCode::Failed, m_debugName + ": missing upload completion fence" };
                if (!m_fence->Wait(timeoutNanoseconds))
                    return { RHICompletionStatusCode::Pending, m_debugName + ": upload fence wait timed out or failed" };
                return { RHICompletionStatusCode::Success, m_debugName + ": upload fence signaled" };
            }

        private:
            std::shared_ptr<RHIFence> m_fence;
            std::string m_debugName;
        };

        struct RetiredAllocation
        {
            uint64_t frameIndex = 0;
            size_t begin = 0;
            size_t end = 0;
        };

        class BackendUploadContext;

        struct RetiredStagingResource
        {
            uint64_t frameIndex = 0u;
            std::shared_ptr<RHIBuffer> buffer;
            std::shared_ptr<RHIFence> fence;
            std::shared_ptr<BackendUploadContext> stagingOwner;
        };

        struct PreparedBufferUpload
        {
            const UploadBufferRequest* request = nullptr;
            std::shared_ptr<RHIBuffer> staging;
        };

        struct PreparedTextureUpload
        {
            const UploadTextureRequest* request = nullptr;
            std::shared_ptr<RHIBuffer> staging;
            uint32_t rowPitch = 0;
            uint32_t slicePitch = 0;
            size_t bufferOffset = 0u;
        };

        std::string MemoryUsageName(const MemoryUsage memoryUsage)
        {
            switch (memoryUsage)
            {
            case MemoryUsage::GPUOnly:
                return "GPUOnly";
            case MemoryUsage::CPUToGPU:
                return "CPUToGPU";
            case MemoryUsage::GPUToCPU:
                return "GPUToCPU";
            default:
                return "Unknown";
            }
        }

        ResourceState ResolveUploadedTextureState(const RHITextureDesc& desc)
        {
            if (HasTextureUsage(desc.usage, TextureUsageFlags::Sampled))
                return ResourceState::ShaderRead;
            if (HasTextureUsage(desc.usage, TextureUsageFlags::Storage))
                return ResourceState::ShaderWrite;
            if (HasTextureUsage(desc.usage, TextureUsageFlags::ColorAttachment))
                return ResourceState::RenderTarget;
            if (HasTextureUsage(desc.usage, TextureUsageFlags::DepthStencilAttachment))
                return ResourceState::DepthWrite;
            if (HasTextureUsage(desc.usage, TextureUsageFlags::CopySrc))
                return ResourceState::CopySrc;
            if (HasTextureUsage(desc.usage, TextureUsageFlags::CopyDst))
                return ResourceState::CopyDst;
            if (HasTextureUsage(desc.usage, TextureUsageFlags::Present))
                return ResourceState::Present;
            return ResourceState::Unknown;
        }

        RHIBarrierDesc BuildBufferBarrier(
            const std::shared_ptr<RHIBuffer>& buffer,
            ResourceState before,
            ResourceState after)
        {
            RHIBarrierDesc barrierDesc;
            RHIBufferBarrier barrier;
            barrier.buffer = buffer;
            barrier.before = before;
            barrier.after = after;
            barrier.sourceStageMask = PipelineStageMask::AllCommands;
            barrier.destinationStageMask = PipelineStageMask::Copy;
            barrier.sourceAccessMask = AccessMask::MemoryRead | AccessMask::MemoryWrite;
            barrier.destinationAccessMask = AccessMask::CopyWrite;
            barrierDesc.bufferBarriers.push_back(std::move(barrier));
            return barrierDesc;
        }

        RHIBarrierDesc BuildTextureBarrier(
            const std::shared_ptr<RHITexture>& texture,
            ResourceState before,
            ResourceState after)
        {
            RHIBarrierDesc barrierDesc;
            RHITextureBarrier barrier;
            barrier.texture = texture;
            barrier.before = before;
            barrier.after = after;
            barrier.sourceStageMask = PipelineStageMask::AllCommands;
            barrier.destinationStageMask = after == ResourceState::CopyDst
                ? PipelineStageMask::Copy
                : PipelineStageMask::AllCommands;
            barrier.sourceAccessMask = AccessMask::MemoryRead | AccessMask::MemoryWrite;
            barrier.destinationAccessMask = after == ResourceState::CopyDst
                ? AccessMask::CopyWrite
                : (AccessMask::MemoryRead | AccessMask::MemoryWrite);
            barrier.subresourceRange = {};
            barrierDesc.textureBarriers.push_back(std::move(barrier));
            return barrierDesc;
        }

        class DefaultUploadContext final : public UploadContext
        {
        public:
            explicit DefaultUploadContext(size_t ringCapacity)
                : m_ring(std::max<size_t>(ringCapacity, 64 * 1024), std::byte{ 0 })
            {
            }

            void BeginFrame(uint64_t frameIndex) override
            {
                m_currentFrameIndex = frameIndex;
            }

            void EndFrame(uint64_t completedFrameIndex) override
            {
                CollectGarbage(completedFrameIndex);
            }

            UploadAllocation Allocate(size_t size, size_t alignment = 1, std::string debugName = {}) override
            {
                UploadAllocation allocation{};
                if (size == 0 || size > m_ring.size() || m_ring.empty())
                    return allocation;

                alignment = std::max<size_t>(alignment, 1);
                size_t alignedOffset = AlignUp(m_head, alignment);
                if (CanAllocateRange(alignedOffset, size))
                    return CommitAllocation(alignedOffset, size, alignment, std::move(debugName));

                if (alignedOffset + size > m_ring.size())
                {
                    alignedOffset = AlignUp(size_t{ 0 }, alignment);
                    if (CanAllocateRange(alignedOffset, size))
                        return CommitAllocation(alignedOffset, size, alignment, std::move(debugName));
                }

                return allocation;
            }

            UploadBatchSubmission SubmitUploadBatch(RHICommandBuffer&, const UploadBatchRequest& request) override
            {
                UploadBatchSubmission submission{};
                for (size_t index = 0u; index < request.bufferUploads.size(); ++index)
                {
                    const auto validation = ValidateUploadBufferRequest(request.bufferUploads[index]);
                    if (!validation.empty())
                    {
                        submission.diagnostic =
                            "UploadBatch " + request.debugName + " bufferUploads[" +
                            std::to_string(index) + "]: " + validation;
                        submission.completion = BuildImmediateToken(false, submission.diagnostic);
                        return submission;
                    }
                    ++submission.acceptedBufferUploads;
                }

                for (size_t index = 0u; index < request.textureUploads.size(); ++index)
                {
                    const auto validation = ValidateUploadTextureRequest(request.textureUploads[index]);
                    if (!validation.empty())
                    {
                        submission.diagnostic =
                            "UploadBatch " + request.debugName + " textureUploads[" +
                            std::to_string(index) + "]: " + validation;
                        submission.completion = BuildImmediateToken(false, submission.diagnostic);
                        return submission;
                    }
                    ++submission.acceptedTextureUploads;
                }

                submission.accepted = submission.acceptedBufferUploads != 0u ||
                    submission.acceptedTextureUploads != 0u;
                if (submission.accepted && request.requireRecordedBackendWork)
                {
                    submission.diagnostic =
                        "UploadBatch " + request.debugName +
                        " requires backend-recorded upload work, but DefaultUploadContext only validates requests";
                    submission.accepted = false;
                    submission.recordedBackendWork = false;
                    submission.completion = BuildImmediateToken(false, submission.diagnostic);
                    return submission;
                }

                submission.diagnostic = submission.accepted
                    ? "DefaultUploadContext accepted upload batch as validation-only; no backend copy/barrier commands were recorded"
                    : "UploadBatch request has no uploads";
                submission.recordedBackendWork = false;
                submission.completion = BuildImmediateToken(submission.accepted, submission.diagnostic);
                return submission;
            }

            UploadSubmission SubmitUploadBuffer(RHICommandBuffer& commandBuffer, const UploadBufferRequest& request) override
            {
                UploadBatchRequest batchRequest;
                batchRequest.bufferUploads.push_back(request);
                batchRequest.debugName = request.debugName;
                const auto batchSubmission = SubmitUploadBatch(commandBuffer, batchRequest);
                return {
                    batchSubmission.accepted,
                    batchSubmission.completion,
                    batchSubmission.accepted ? std::string{} : batchSubmission.diagnostic
                };
            }

            UploadSubmission SubmitUploadTexture(RHICommandBuffer& commandBuffer, const UploadTextureRequest& request) override
            {
                UploadBatchRequest batchRequest;
                batchRequest.textureUploads.push_back(request);
                batchRequest.debugName = request.debugName;
                const auto batchSubmission = SubmitUploadBatch(commandBuffer, batchRequest);
                return {
                    batchSubmission.accepted,
                    batchSubmission.completion,
                    batchSubmission.accepted ? std::string{} : batchSubmission.diagnostic
                };
            }

            bool UploadBuffer(RHICommandBuffer& commandBuffer, const UploadBufferRequest& request) override
            {
                return SubmitUploadBuffer(commandBuffer, request).accepted;
            }

            bool UploadTexture(RHICommandBuffer& commandBuffer, const UploadTextureRequest& request) override
            {
                return SubmitUploadTexture(commandBuffer, request).accepted;
            }

            void CollectGarbage(uint64_t completedFrameIndex) override
            {
                while (!m_retiredAllocations.empty() && m_retiredAllocations.front().frameIndex <= completedFrameIndex)
                {
                    m_tail = m_retiredAllocations.front().end;
                    m_retiredAllocations.pop_front();
                }

                if (m_retiredAllocations.empty() && m_tail == m_head)
                {
                    m_tail = 0;
                    m_head = 0;
                }
            }

        private:
            static size_t AlignUp(size_t value, size_t alignment)
            {
                return (value + alignment - 1) & ~(alignment - 1);
            }

            bool CanAllocateRange(size_t begin, size_t size) const
            {
                const size_t end = begin + size;
                if (size == 0 || begin >= m_ring.size() || end > m_ring.size() || end < begin)
                    return false;

                return std::none_of(
                    m_retiredAllocations.begin(),
                    m_retiredAllocations.end(),
                    [begin, end](const RetiredAllocation& retired)
                    {
                        return begin < retired.end && end > retired.begin;
                    });
            }

            UploadAllocation CommitAllocation(
                size_t alignedOffset,
                size_t size,
                size_t alignment,
                std::string debugName)
            {
                UploadAllocation allocation{};
                allocation.cpuAddress = m_ring.data() + alignedOffset;
                allocation.gpuOffset = alignedOffset;
                allocation.size = size;
                allocation.alignment = alignment;
                allocation.debugName = std::move(debugName);
                m_head = alignedOffset + size;
                m_retiredAllocations.push_back({ m_currentFrameIndex, alignedOffset, alignedOffset + size });
                return allocation;
            }

            static std::string ValidateUploadBufferRequest(const UploadBufferRequest& request)
            {
                if (request.destination == nullptr || request.data == nullptr || request.size == 0)
                    return "UploadBuffer request is missing destination, data, or size";
                const auto destinationSize = request.destination->GetDesc().size;
                if (request.destinationOffset > destinationSize || request.size > destinationSize - request.destinationOffset)
                    return "UploadBuffer range is outside the destination buffer";
                if (request.destination->GetDesc().memoryUsage != MemoryUsage::GPUOnly)
                    return "UploadBuffer destination uses " +
                        MemoryUsageName(request.destination->GetDesc().memoryUsage) +
                        " memory; buffer upload destinations must be GPUOnly";
                return {};
            }

        public:
            static std::string ValidateUploadTextureRequest(const UploadTextureRequest& request)
            {
                if (request.destination == nullptr || request.data == nullptr || request.dataSize == 0)
                    return "UploadTexture request is missing destination, data, or dataSize";
                if (request.destination->GetDesc().memoryUsage != MemoryUsage::GPUOnly)
                    return "UploadTexture destination uses " +
                        MemoryUsageName(request.destination->GetDesc().memoryUsage) +
                        " memory; texture upload destinations must be GPUOnly";
                TextureUploadRegionLayout layout;
                std::string error;
                if (!ValidateTextureUploadRegion(request.destination->GetDesc(), request.mipLevel,
                    request.arrayLayer, request.textureOffset, request.extent, request.rowPitch,
                    request.slicePitch, request.dataSize, layout, error))
                    return error;
                return {};
            }

        private:
            static std::shared_ptr<RHICompletionToken> BuildImmediateToken(bool accepted, const std::string& diagnostic)
            {
                return std::make_shared<CompletedUploadToken>(RHICompletionStatus{
                    accepted ? RHICompletionStatusCode::Success : RHICompletionStatusCode::Failed,
                    diagnostic
                });
            }

        private:
            uint64_t m_currentFrameIndex = 0;
            size_t m_head = 0;
            size_t m_tail = 0;
            std::vector<std::byte> m_ring;
            std::deque<RetiredAllocation> m_retiredAllocations;
        };

        class BackendUploadContext final : public UploadContext
        {
        public:
            BackendUploadContext(std::shared_ptr<UploadBackend> backend, size_t ringCapacity, size_t cacheLimit = 48u * 1024u * 1024u)
                : m_backend(std::move(backend))
                , m_validationContext(CreateDefaultUploadContext(ringCapacity))
                , m_cacheLimit(cacheLimit)
            {
            }

            void BeginFrame(uint64_t frameIndex) override
            {
                m_currentFrameIndex = frameIndex;
                if (m_validationContext != nullptr)
                    m_validationContext->BeginFrame(frameIndex);
            }

            void EndFrame(uint64_t completedFrameIndex) override
            {
                if (m_validationContext != nullptr)
                    m_validationContext->EndFrame(completedFrameIndex);
                CollectGarbage(completedFrameIndex);
            }

            UploadAllocation Allocate(size_t size, size_t alignment = 1, std::string debugName = {}) override
            {
                return m_validationContext != nullptr
                    ? m_validationContext->Allocate(size, alignment, std::move(debugName))
                    : UploadAllocation{};
            }

            UploadBatchSubmission SubmitUploadBatch(RHICommandBuffer& commandBuffer, const UploadBatchRequest& request) override
            {
                UploadBatchSubmission validation = m_validationContext != nullptr
                    ? m_validationContext->SubmitUploadBatch(commandBuffer, BuildValidationOnlyRequest(request))
                    : UploadBatchSubmission{};
                if (!validation.accepted)
                    return validation;

                if (m_backend == nullptr)
                {
                    validation.accepted = false;
                    validation.recordedBackendWork = false;
                    validation.diagnostic =
                        "UploadBatch " + request.debugName + " requires backend upload work, but no backend is attached";
                    validation.completion = BuildImmediateToken(false, validation.diagnostic);
                    return validation;
                }

                UploadBatchSubmission submission{};
                submission.acceptedBufferUploads = validation.acceptedBufferUploads;
                submission.acceptedTextureUploads = validation.acceptedTextureUploads;
                submission.accepted = true;
                submission.recordedBackendWork = true;

                std::vector<PreparedBufferUpload> preparedBufferUploads;
                preparedBufferUploads.reserve(request.bufferUploads.size());
                for (size_t index = 0u; index < request.bufferUploads.size(); ++index)
                {
                    if (!PrepareBufferUpload(request.bufferUploads[index], request.debugName, index, submission, preparedBufferUploads))
                        return submission;
                }

                std::vector<PreparedTextureUpload> preparedTextureUploads;
                preparedTextureUploads.reserve(request.textureUploads.size());
                if (!PrepareTextureUploads(request.textureUploads, request.debugName, submission, preparedTextureUploads))
                    return submission;

                for (auto& preparedUpload : preparedBufferUploads)
                    RecordBufferUpload(commandBuffer, preparedUpload);

                RecordTextureUploads(commandBuffer, request.completionFence, preparedTextureUploads);

                submission.diagnostic = "UploadBatch " + request.debugName + " recorded backend upload work";
                submission.completion = BuildCompletionToken(request, submission.diagnostic);
                return submission;
            }

            UploadSubmission SubmitUploadBuffer(RHICommandBuffer& commandBuffer, const UploadBufferRequest& request) override
            {
                UploadBatchRequest batchRequest;
                batchRequest.bufferUploads.push_back(request);
                batchRequest.requireRecordedBackendWork = true;
                batchRequest.debugName = request.debugName;
                const auto batchSubmission = SubmitUploadBatch(commandBuffer, batchRequest);
                return {
                    batchSubmission.accepted,
                    batchSubmission.completion,
                    batchSubmission.accepted ? std::string{} : batchSubmission.diagnostic
                };
            }

            UploadSubmission SubmitUploadTexture(RHICommandBuffer& commandBuffer, const UploadTextureRequest& request) override
            {
                UploadBatchRequest batchRequest;
                batchRequest.textureUploads.push_back(request);
                batchRequest.requireRecordedBackendWork = true;
                batchRequest.debugName = request.debugName;
                const auto batchSubmission = SubmitUploadBatch(commandBuffer, batchRequest);
                return {
                    batchSubmission.accepted,
                    batchSubmission.completion,
                    batchSubmission.accepted ? std::string{} : batchSubmission.diagnostic
                };
            }

            bool UploadBuffer(RHICommandBuffer& commandBuffer, const UploadBufferRequest& request) override
            {
                return SubmitUploadBuffer(commandBuffer, request).accepted;
            }

            bool UploadTexture(RHICommandBuffer& commandBuffer, const UploadTextureRequest& request) override
            {
                return SubmitUploadTexture(commandBuffer, request).accepted;
            }

            void CollectGarbage(uint64_t completedFrameIndex) override
            {
                const auto safeFrameIndex = completedFrameIndex == 0u ? 0u : completedFrameIndex - 1u;
                const auto retire = [&](RetiredStagingResource& retired)
                {
                    if (!retired.fence)
                        return retired.frameIndex <= safeFrameIndex;
                    if (retired.frameIndex > completedFrameIndex || !retired.fence->IsSignaled())
                        return false;
                    auto* owner = retired.stagingOwner ? retired.stagingOwner.get() : this;
                    owner->CacheCompletedTextureStaging(std::move(retired.buffer));
                    return true;
                };
                std::erase_if(m_retiredStagingBuffers, retire);
            }

            bool PrepareTextureUploads(
                const std::vector<UploadTextureRequest>& requests,
                const std::string& name,
                UploadBatchSubmission& submission,
                std::vector<PreparedTextureUpload>& preparedTextureUploads)
            {
                std::vector<uint8_t> packed;
                size_t groupStart = 0u;
                for (const auto& texture : requests)
                {
                    if (!PrepareTextureUpload(texture, name, submission, preparedTextureUploads, packed, groupStart))
                        return false;
                }
                return StageTextureGroup(name, groupStart, submission, preparedTextureUploads, packed);
            }

            void RecordTextureUploads(
                RHICommandBuffer& commandBuffer,
                const std::shared_ptr<RHIFence>& fence,
                std::vector<PreparedTextureUpload>& preparedTextureUploads,
                const std::shared_ptr<BackendUploadContext>& stagingOwner = {})
            {
                for (size_t index = 0; index < preparedTextureUploads.size(); ++index)
                {
                    auto& upload = preparedTextureUploads[index];
                    const bool first = index == 0u || !ContinuesMipChain(preparedTextureUploads[index - 1u], upload);
                    const bool last = index + 1u == preparedTextureUploads.size() || !ContinuesMipChain(upload, preparedTextureUploads[index + 1u]);
                    RecordTextureUpload(commandBuffer, upload, first, last);
                    if (index + 1u == preparedTextureUploads.size() || preparedTextureUploads[index + 1u].staging != upload.staging)
                        RetireStagingBuffer(std::move(upload.staging), fence, stagingOwner);
                }
            }

        private:
            static std::shared_ptr<RHICompletionToken> BuildImmediateToken(bool accepted, const std::string& diagnostic)
            {
                return std::make_shared<CompletedUploadToken>(RHICompletionStatus{
                    accepted ? RHICompletionStatusCode::Success : RHICompletionStatusCode::Failed,
                    diagnostic
                });
            }

            static UploadBatchRequest BuildValidationOnlyRequest(const UploadBatchRequest& request)
            {
                UploadBatchRequest validationRequest = request;
                validationRequest.requireRecordedBackendWork = false;
                return validationRequest;
            }

            static std::shared_ptr<RHICompletionToken> BuildCompletionToken(
                const UploadBatchRequest& request,
                const std::string& diagnostic)
            {
                if (request.completionFence != nullptr)
                {
                    const std::string debugName = request.debugName.empty()
                        ? "UploadBatchCompletion"
                        : "UploadBatch " + request.debugName;
                    return std::make_shared<FenceBackedUploadToken>(request.completionFence, debugName);
                }
                return BuildImmediateToken(true, diagnostic);
            }

            bool PrepareBufferUpload(
                const UploadBufferRequest& request,
                const std::string& batchName,
                size_t index,
                UploadBatchSubmission& submission,
                std::vector<PreparedBufferUpload>& preparedUploads)
            {
                auto staging = m_backend->CreateStagingBuffer(
                    request.data,
                    request.size,
                    request.debugName.empty() ? batchName + "BufferUpload" + std::to_string(index) : request.debugName);
                if (staging == nullptr)
                {
                    return FailSubmission(
                        submission,
                        "UploadBatch " + batchName + " bufferUploads[" + std::to_string(index) +
                        "]: backend failed to create staging buffer");
                }

                preparedUploads.push_back({ &request, std::move(staging) });
                return true;
            }

            static constexpr size_t kMaxSharedTextureBytes = 1024u * 1024u;

            bool PrepareTextureUpload(
                const UploadTextureRequest& request,
                const std::string& batchName,
                UploadBatchSubmission& submission,
                std::vector<PreparedTextureUpload>& preparedUploads,
                std::vector<uint8_t>& packed,
                size_t& groupStart)
            {
                TextureUploadRegionLayout layout;
                std::string error;
                if (!ValidateTextureUploadRegion(request.destination->GetDesc(), request.mipLevel,
                    request.arrayLayer, request.textureOffset, request.extent, request.rowPitch,
                    request.slicePitch, request.dataSize, layout, error))
                    return FailSubmission(submission, std::move(error));
                const uint64_t rowAlignment = (std::max)(m_backend->TextureRowAlignment(), 1u);
                const uint64_t sliceAlignment = (std::max)(m_backend->TextureSliceAlignment(), 1u);
                const uint64_t nativeRow = (uint64_t(layout.rowBytes) + rowAlignment - 1) / rowAlignment * rowAlignment;
                if (nativeRow > UINT32_MAX)
                    return FailSubmission(submission, "Texture upload staging size overflow");
                const uint64_t nativeSlice = (nativeRow * layout.rows + sliceAlignment - 1) / sliceAlignment * sliceAlignment;
                if (nativeSlice > UINT32_MAX)
                    return FailSubmission(submission, "Texture upload staging size overflow");

                const auto* format = GetTextureFormatDescriptor(request.destination->GetDesc().format);
                const uint64_t placement = std::lcm(sliceAlignment, std::lcm(uint64_t{4}, uint64_t{format->bytesPerBlock}));
                const uint64_t bytes = nativeSlice * request.extent.depth;
                if (bytes > SIZE_MAX)
                    return FailSubmission(submission, "Texture upload staging size overflow");
                const bool share = bytes <= kMaxSharedTextureBytes && (format->isCompressed || request.destination->GetDesc().format == TextureFormat::RGBA8);
                uint64_t offset = (packed.size() + placement - 1u) / placement * placement;
                if (!packed.empty() && (!share || offset > kMaxSharedTextureBytes - bytes))
                {
                    if (!StageTextureGroup(batchName, groupStart, submission, preparedUploads, packed))
                        return false;
                    offset = 0u;
                }
                if (!share && layout.rowBytes == nativeRow && layout.rowPitch == nativeRow && layout.slicePitch == nativeSlice && layout.requiredBytes == bytes)
                {
                    auto staging = StageTextureBytes(request, batchName, groupStart, submission, request.data, static_cast<size_t>(bytes));
                    if (!staging)
                        return false;
                    preparedUploads.push_back({&request, std::move(staging), layout.rowPitch, layout.slicePitch, 0u});
                    groupStart = preparedUploads.size();
                    return true;
                }
                packed.resize(static_cast<size_t>(offset + bytes));
                const auto* source = static_cast<const uint8_t*>(request.data);
                for (uint32_t z = 0; z < request.extent.depth; ++z)
                    for (uint32_t y = 0; y < layout.rows; ++y)
                        std::memcpy(packed.data() + offset + z * nativeSlice + y * nativeRow,
                                    source + uint64_t(z) * layout.slicePitch + uint64_t(y) * layout.rowPitch,
                                    layout.rowBytes);
                preparedUploads.push_back({&request, {}, static_cast<uint32_t>(nativeRow), static_cast<uint32_t>(nativeSlice), static_cast<size_t>(offset)});
                return share || StageTextureGroup(batchName, groupStart, submission, preparedUploads, packed);
            }

            void CacheCompletedTextureStaging(std::shared_ptr<RHIBuffer> buffer)
            {
                std::lock_guard lock(m_cacheMutex);
                constexpr size_t maxCachedBuffers = 64u;
                const auto& desc = buffer->GetDesc();
                if (desc.memoryUsage != MemoryUsage::CPUToGPU || desc.usage != BufferUsageFlags::CopySrc || desc.size == 0u || desc.size > m_cacheLimit - m_cachedBytes || m_completedStaging.size() >= maxCachedBuffers)
                    return;
                m_cachedBytes += desc.size;
                m_completedStaging.push_back(std::move(buffer));
            }

            std::shared_ptr<RHIBuffer> TakeCompletedTextureStaging(size_t bytes)
            {
                std::lock_guard lock(m_cacheMutex);
                // Command buffers may retain a resource beyond its GPU fence until reset.
                auto best = m_completedStaging.end();
                for (auto it = m_completedStaging.begin(); it != m_completedStaging.end(); ++it)
                {
                    if (it->use_count() != 1 || (*it)->GetDesc().size < bytes)
                        continue;
                    if (best == m_completedStaging.end() || (*it)->GetDesc().size < (*best)->GetDesc().size)
                        best = it;
                }
                if (best == m_completedStaging.end())
                    return {};

                auto staging = std::move(*best);
                m_completedStaging.erase(best);
                m_cachedBytes -= staging->GetDesc().size;
                return staging;
            }

            std::shared_ptr<RHIBuffer> ReuseCompletedTextureStaging(const void* data, size_t bytes)
            {
                auto staging = TakeCompletedTextureStaging(bytes);
                if (!staging)
                    return {};
                RHIBufferUploadDesc update;
                update.data = data;
                update.dataSize = bytes;
                const auto result = staging->UpdateData(update);
                if (!result.Succeeded() || result.completion)
                    return {};
                return staging;
            }

            std::shared_ptr<RHIBuffer> StageTextureBytes(
                const UploadTextureRequest& request,
                const std::string& batchName,
                size_t first,
                UploadBatchSubmission& submission,
                const void* data,
                size_t bytes)
            {
                if (auto reused = ReuseCompletedTextureStaging(data, bytes))
                    return reused;
                auto staging = m_backend->CreateStagingBuffer(
                    data,
                    bytes,
                    request.debugName.empty() ? batchName + "TextureUpload" + std::to_string(first) : request.debugName);
                if (!staging)
                    FailSubmission(submission, "UploadBatch " + batchName + " textureUploads[" + std::to_string(first) + "]: backend failed to create staging buffer");
                return staging;
            }

            bool StageTextureGroup(
                const std::string& batchName,
                size_t& first,
                UploadBatchSubmission& submission,
                std::vector<PreparedTextureUpload>& uploads,
                std::vector<uint8_t>& packed)
            {
                if (packed.empty())
                    return true;

                auto staging = StageTextureBytes(*uploads[first].request, batchName, first, submission, packed.data(), packed.size());
                if (!staging)
                    return false;
                for (size_t index = first; index < uploads.size(); ++index)
                    uploads[index].staging = staging;
                first = uploads.size();
                packed.clear();
                return true;
            }

            void RecordBufferUpload(
                RHICommandBuffer& commandBuffer,
                PreparedBufferUpload& preparedUpload)
            {
                const auto& request = *preparedUpload.request;
                const auto beforeState = request.destination->GetState();
                commandBuffer.Barrier(BuildBufferBarrier(request.destination, beforeState, ResourceState::CopyDst));
                commandBuffer.CopyBuffer(
                    preparedUpload.staging,
                    request.destination,
                    RHIBufferCopyRegion{ 0u, request.destinationOffset, request.size });
                commandBuffer.Barrier(BuildBufferBarrier(request.destination, ResourceState::CopyDst, beforeState));
                RetireStagingBuffer(std::move(preparedUpload.staging));
            }

            static bool ContinuesMipChain(const PreparedTextureUpload& previous, const PreparedTextureUpload& next)
            {
                const auto& a = *previous.request;
                const auto& b = *next.request;
                return a.destination == b.destination && a.arrayLayer == b.arrayLayer && b.mipLevel == a.mipLevel + 1u;
            }

            void RecordTextureUpload(
                RHICommandBuffer& commandBuffer,
                PreparedTextureUpload& preparedUpload,
                bool first,
                bool last)
            {
                const auto& request = *preparedUpload.request;
                if (first)
                    commandBuffer.Barrier(BuildTextureBarrier(request.destination, request.destination->GetState(), ResourceState::CopyDst));

                RHIBufferToTextureCopyDesc copyDesc;
                copyDesc.source = preparedUpload.staging;
                copyDesc.destination = request.destination;
                copyDesc.bufferOffset = preparedUpload.bufferOffset;
                copyDesc.mipLevel = request.mipLevel;
                copyDesc.arrayLayer = request.arrayLayer;
                copyDesc.textureOffset = request.textureOffset;
                copyDesc.extent = request.extent;
                copyDesc.rowPitch = preparedUpload.rowPitch;
                copyDesc.slicePitch = preparedUpload.slicePitch;
                commandBuffer.CopyBufferToTexture(copyDesc);

                if (last)
                    commandBuffer.Barrier(BuildTextureBarrier(request.destination, ResourceState::CopyDst, ResolveUploadedTextureState(request.destination->GetDesc())));
            }

            bool FailSubmission(UploadBatchSubmission& submission, std::string diagnostic)
            {
                submission.accepted = false;
                submission.recordedBackendWork = false;
                submission.diagnostic = std::move(diagnostic);
                submission.completion = BuildImmediateToken(false, submission.diagnostic);
                return false;
            }

            void RetireStagingBuffer(
                std::shared_ptr<RHIBuffer> buffer,
                std::shared_ptr<RHIFence> fence = {},
                const std::shared_ptr<BackendUploadContext>& owner = {})
            {
                if (buffer == nullptr)
                    return;
                m_retiredStagingBuffers.push_back({m_currentFrameIndex, std::move(buffer), std::move(fence), owner.get() == this ? nullptr : owner});
            }

        private:
            std::shared_ptr<UploadBackend> m_backend;
            std::shared_ptr<UploadContext> m_validationContext;
            std::deque<RetiredStagingResource> m_retiredStagingBuffers;
            const size_t m_cacheLimit;
            std::mutex m_cacheMutex;
            std::vector<std::shared_ptr<RHIBuffer>> m_completedStaging;
            size_t m_cachedBytes = 0u;
            uint64_t m_currentFrameIndex = 0u;
        };
        } // namespace

        class StagedTextureBatch
        {
        public:
            std::shared_ptr<BackendUploadContext> owner;
            std::vector<UploadTextureRequest> requests;
            std::vector<PreparedTextureUpload> uploads;
        };

        std::shared_ptr<UploadContext> CreateTextureStagingContext(std::shared_ptr<UploadBackend> backend)
        {
            if (!backend)
                return {};
            return std::make_shared<BackendUploadContext>(std::move(backend), 0u, 128u * 1024u * 1024u);
        }

        std::shared_ptr<StagedTextureBatch> StageTextureBatch(
            const std::shared_ptr<UploadContext>& context,
            std::vector<UploadTextureRequest> requests,
            std::string& error)
        {
            auto backend = std::dynamic_pointer_cast<BackendUploadContext>(context);
            if (!backend || requests.empty())
            {
                error = "Texture staging requires a backend and at least one mip";
                return {};
            }
            for (const auto& request : requests)
            {
                error = DefaultUploadContext::ValidateUploadTextureRequest(request);
                if (!error.empty())
                    return {};
            }

            auto batch = std::make_shared<StagedTextureBatch>();
            batch->owner = backend;
            batch->requests = std::move(requests);
            batch->uploads.reserve(batch->requests.size());
            UploadBatchSubmission submission;
            if (!backend->PrepareTextureUploads(batch->requests, "TextureRuntimeUploadBatch", submission, batch->uploads))
            {
                error = std::move(submission.diagnostic);
                return {};
            }
            for (auto& request : batch->requests)
                request.data = nullptr;
            return batch;
        }

        bool RecordStagedTextureBatch(
            UploadContext& context,
            RHICommandBuffer& commands,
            const std::shared_ptr<RHIFence>& fence,
            StagedTextureBatch& batch)
        {
            auto* backend = dynamic_cast<BackendUploadContext*>(&context);
            if (!backend || !fence || batch.uploads.empty())
                return false;
            backend->RecordTextureUploads(commands, fence, batch.uploads, batch.owner);
            batch.uploads.clear();
            return true;
        }

    std::shared_ptr<UploadContext> CreateDefaultUploadContext(size_t ringCapacity)
    {
        return std::make_shared<DefaultUploadContext>(ringCapacity);
    }

    std::shared_ptr<UploadContext> CreateBackendUploadContext(
        std::shared_ptr<UploadBackend> backend,
        size_t ringCapacity)
    {
        return std::make_shared<BackendUploadContext>(std::move(backend), ringCapacity);
    }
}
