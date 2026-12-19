#ifndef NOMINMAX
    #define NOMINMAX
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <concepts>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Core/ResourceManagement/TextureManager.h"
#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/ResourceManagement/ArtifactRequestPaths.h"
#include "Rendering/Context/Driver.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Context/DriverInternal.h"
#include "Rendering/Context/RenderScenePackageBuilder.h"
#include "Rendering/Context/RhiCommandListExecutor.h"
#include "Rendering/Context/SwapchainResizePolicy.h"
#include "Rendering/Core/CompositeRenderer.h"
#include "Rendering/Data/FrameDescriptor.h"
#include "Rendering/Entities/Camera.h"
#include "Rendering/FrameGraph/FrameGraphBuffer.h"
#include "Rendering/FrameGraph/FrameGraphExecutionContext.h"
#include "Rendering/FrameGraph/FrameGraphTexture.h"
#include "Rendering/RHI/Backends/DX12/DX12Resource.h"
#include "Rendering/RHI/Core/RHIBinding.h"
#include "Rendering/RHI/Core/RHICommand.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/RHI/Core/RHISwapchain.h"
#include "Rendering/RHI/Utils/UploadContext/UploadContext.h"
#include "Rendering/RHI/Utils/ResourceStateTracker/ResourceStateTracker.h"
#include "Rendering/Resources/ShaderType.h"
#include "Rendering/Resources/Mesh.h"
#include "Rendering/Settings/DriverSettings.h"
#include "Rendering/SceneRendererFactory.h"
#include "Rendering/SceneReadbackStats.h"
#include "SceneSystem/Scene.h"
#include "Core/ServiceLocator.h"
#include "Tests/Support/RenderingThreadTestHelpers.h"

namespace
{
    class ScopedLocatedDriver final
    {
    public:
        explicit ScopedLocatedDriver(NLS::Render::Driver& driver)
        {
            if (NLS::Core::ServiceLocator::Contains<NLS::Render::Driver>())
                m_previous = &NLS::Core::ServiceLocator::Get<NLS::Render::Driver>();
            NLS::Core::ServiceLocator::Provide<NLS::Render::Driver>(driver);
        }

        ~ScopedLocatedDriver()
        {
            if (m_previous != nullptr)
                NLS::Core::ServiceLocator::Provide<NLS::Render::Driver>(*m_previous);
            else
                NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();
        }

    private:
        NLS::Render::Driver* m_previous = nullptr;
    };

    template<typename T>
    concept HasRawNativeTextureHandle = requires(T& texture)
    {
        texture.GetNativeTextureHandle();
    };

    template<typename T>
    concept HasTaggedNativeImageHandle = requires(T& texture)
    {
        { texture.GetNativeImageHandle() } -> std::same_as<NLS::Render::NativeHandle>;
    };

    class ContractAdapter final : public NLS::Render::RHIAdapter
    {
    public:
        std::string_view GetDebugName() const override { return "ContractAdapter"; }
        NLS::Render::NativeBackendType GetBackendType() const override
        {
            return NLS::Render::NativeBackendType::DX12;
        }
        std::string_view GetVendor() const override { return "ContractVendor"; }
        std::string_view GetHardware() const override { return "ContractHardware"; }
    };

    class ContractCompletionToken final : public NLS::Render::RHICompletionToken
    {
    public:
        explicit ContractCompletionToken(NLS::Render::RHICompletionStatus status)
            : m_status(std::move(status))
        {
        }

        std::string_view GetDebugName() const override { return "ContractCompletionToken"; }
        NLS::Render::RHICompletionStatus Poll() override { return m_status; }
        bool IsComplete() override { return m_status.IsComplete(); }
        NLS::Render::RHICompletionStatus GetStatus() override { return m_status; }
        NLS::Render::RHICompletionStatus Wait(uint64_t = 0) override
        {
            ++waitCalls;
            return m_status;
        }
        void SetStatus(NLS::Render::RHICompletionStatus status)
        {
            m_status = std::move(status);
        }

        size_t waitCalls = 0u;

    private:
        NLS::Render::RHICompletionStatus m_status;
    };

    class ContractFence final : public NLS::Render::RHIFence
    {
    public:
        std::string_view GetDebugName() const override { return "ContractFence"; }
        bool IsSignaled() const override { return signaled; }
        void Reset() override
        {
            signaled = false;
            ++resetCalls;
        }
        bool Wait(uint64_t timeoutNanoseconds = 0) override
        {
            lastWaitTimeoutNanoseconds = timeoutNanoseconds;
            signaled = waitResult;
            ++waitCalls;
            return waitResult;
        }
        NLS::Render::NativeHandle GetNativeFenceHandle() override
        {
            return { NLS::Render::BackendType::DX12, this };
        }

        bool signaled = false;
        bool waitResult = true;
        uint64_t lastWaitTimeoutNanoseconds = 0u;
        size_t resetCalls = 0u;
        size_t waitCalls = 0u;
    };

    class ContractSemaphore final : public NLS::Render::RHISemaphore
    {
    public:
        std::string_view GetDebugName() const override { return "ContractSemaphore"; }
        bool IsSignaled() const override { return signaled; }
        void Reset() override
        {
            signaled = false;
            waitValue = 0u;
            ++resetCalls;
        }
        NLS::Render::NativeHandle GetNativeSemaphoreHandle() override
        {
            return { NLS::Render::BackendType::DX12, this, waitValue };
        }

        bool signaled = false;
        uint64_t waitValue = 0u;
        size_t resetCalls = 0u;
    };

    class ContractTexture final : public NLS::Render::RHITexture
    {
    public:
        ContractTexture() = default;

        explicit ContractTexture(NLS::Render::RHITextureDesc desc)
            : m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override
        {
            return m_desc.debugName.empty() ? std::string_view("ContractTexture") : std::string_view(m_desc.debugName);
        }
        const NLS::Render::RHITextureDesc& GetDesc() const override { return m_desc; }
        NLS::Render::ResourceState GetState() const override { return reportedState; }
        NLS::Render::NativeHandle GetNativeImageHandle() override
        {
            return { NLS::Render::BackendType::DX12, this };
        }

        NLS::Render::ResourceState reportedState = NLS::Render::ResourceState::Unknown;

    private:
        NLS::Render::RHITextureDesc m_desc {};
    };

    class ContractTextureView final : public NLS::Render::RHITextureView
    {
    public:
        ContractTextureView() = default;

        ContractTextureView(
            std::shared_ptr<NLS::Render::RHITexture> texture,
            NLS::Render::RHITextureViewDesc desc)
            : m_texture(std::move(texture))
            , m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override
        {
            return m_desc.debugName.empty()
                ? std::string_view("ContractTextureView")
                : std::string_view(m_desc.debugName);
        }
        const NLS::Render::RHITextureViewDesc& GetDesc() const override { return m_desc; }
        const std::shared_ptr<NLS::Render::RHITexture>& GetTexture() const override { return m_texture; }

    private:
        std::shared_ptr<NLS::Render::RHITexture> m_texture;
        NLS::Render::RHITextureViewDesc m_desc {};
    };

    class WritableOnlyDepthStencilTextureView final : public NLS::Render::RHITextureView
    {
    public:
        WritableOnlyDepthStencilTextureView()
            : m_texture(std::make_shared<ContractTexture>())
        {
        }

        std::string_view GetDebugName() const override { return "WritableOnlyDepthStencilTextureView"; }
        const NLS::Render::RHITextureViewDesc& GetDesc() const override { return m_desc; }
        const std::shared_ptr<NLS::Render::RHITexture>& GetTexture() const override { return m_texture; }
        NLS::Render::NativeHandle GetNativeDepthStencilView() override
        {
            return { NLS::Render::BackendType::DX12, this };
        }

    private:
        std::shared_ptr<NLS::Render::RHITexture> m_texture;
        NLS::Render::RHITextureViewDesc m_desc {};
    };

    class ContractBuffer final : public NLS::Render::RHIBuffer
    {
    public:
        explicit ContractBuffer(NLS::Render::RHIBufferDesc desc)
            : m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override
        {
            return m_desc.debugName.empty() ? std::string_view("ContractBuffer") : std::string_view(m_desc.debugName);
        }
        const NLS::Render::RHIBufferDesc& GetDesc() const override { return m_desc; }
        NLS::Render::ResourceState GetState() const override { return NLS::Render::ResourceState::Unknown; }
        uint64_t GetGPUAddress() const override { return 0u; }
        NLS::Render::RHIUpdateResult UpdateData(
            const NLS::Render::RHIBufferUploadDesc& uploadDesc) override
        {
            if (!uploadDesc.HasData())
                return { NLS::Render::RHIUpdateStatusCode::InvalidArgument, "missing data" };
            if (uploadDesc.destinationOffset + uploadDesc.dataSize > m_desc.size)
                return { NLS::Render::RHIUpdateStatusCode::InvalidArgument, "out of bounds" };
            ++updateCalls;
            return { NLS::Render::RHIUpdateStatusCode::Success, {} };
        }
        NLS::Render::NativeHandle GetNativeBufferHandle() override
        {
            return { NLS::Render::BackendType::DX12, this };
        }

        size_t updateCalls = 0u;

    private:
        NLS::Render::RHIBufferDesc m_desc {};
    };

    class ContractCommandBuffer final : public NLS::Render::RHICommandBuffer
    {
    public:
        std::string_view GetDebugName() const override { return "ContractCommandBuffer"; }
        void Begin() override
        {
            recording = true;
            ++beginCalls;
        }
        void End() override
        {
            recording = false;
            ++endCalls;
        }
        void Reset() override
        {
            recording = false;
            ++resetCalls;
        }
        bool IsRecording() const override { return recording; }
        NLS::Render::NativeHandle GetNativeCommandBuffer() const override { return {}; }
        void BeginRenderPass(const NLS::Render::RHIRenderPassDesc&) override {}
        void EndRenderPass() override {}
        void SetViewport(const NLS::Render::RHIViewport&) override {}
        void SetScissor(const NLS::Render::RHIRect2D&) override {}
        void BindGraphicsPipeline(const std::shared_ptr<NLS::Render::RHIGraphicsPipeline>&) override {}
        void BindComputePipeline(const std::shared_ptr<NLS::Render::RHIComputePipeline>&) override {}
        void BindBindingSet(uint32_t, const std::shared_ptr<NLS::Render::RHIBindingSet>&) override {}
        void PushConstants(NLS::Render::ShaderStageMask, uint32_t, uint32_t, const void*) override {}
        void BindVertexBuffer(uint32_t, const NLS::Render::RHIVertexBufferView&) override {}
        void BindIndexBuffer(const NLS::Render::RHIIndexBufferView&) override {}
        void Draw(uint32_t, uint32_t, uint32_t, uint32_t) override {}
        void DrawIndexed(uint32_t, uint32_t, uint32_t, int32_t, uint32_t) override {}
        void Dispatch(uint32_t, uint32_t, uint32_t) override {}
        void CopyBuffer(
            const std::shared_ptr<NLS::Render::RHIBuffer>&,
            const std::shared_ptr<NLS::Render::RHIBuffer>&,
            const NLS::Render::RHIBufferCopyRegion&) override {}
        void CopyBufferToTexture(const NLS::Render::RHIBufferToTextureCopyDesc& copy) override
        {
            textureCopies.push_back(copy);
        }
        std::vector<NLS::Render::RHIBufferToTextureCopyDesc> textureCopies;
        void CopyTexture(const NLS::Render::RHITextureCopyDesc&) override {}
        void Barrier(const NLS::Render::RHIBarrierDesc& barrierDesc) override
        {
            ++barrierCalls;
            lastBarrierDesc = barrierDesc;
        }

        bool recording = false;
        size_t beginCalls = 0u;
        size_t endCalls = 0u;
        size_t resetCalls = 0u;
        size_t barrierCalls = 0u;
        NLS::Render::RHIBarrierDesc lastBarrierDesc;
    };

    class ContractCommandPool final : public NLS::Render::RHICommandPool
    {
    public:
        std::string_view GetDebugName() const override { return "ContractCommandPool"; }
        NLS::Render::QueueType GetQueueType() const override { return NLS::Render::QueueType::Graphics; }
        std::shared_ptr<NLS::Render::RHICommandBuffer> CreateCommandBuffer(std::string = {}) override
        {
            return commandBuffer;
        }
        void Reset() override
        {
            ++resetCalls;
            if (onReset)
                onReset();
        }

        std::shared_ptr<ContractCommandBuffer> commandBuffer;
        size_t resetCalls = 0u;
        std::function<void()> onReset;
    };

    class ContractQueue final : public NLS::Render::RHIQueue
    {
    public:
        std::string_view GetDebugName() const override { return "ContractQueue"; }
        NLS::Render::QueueType GetType() const override { return NLS::Render::QueueType::Graphics; }
        void Submit(const NLS::Render::RHISubmitDesc& submitDesc) override
        {
            ++submitCalls;
            lastSubmitDesc = submitDesc;
            for (const auto& semaphore : submitDesc.signalSemaphores)
            {
                auto contractSemaphore = std::dynamic_pointer_cast<ContractSemaphore>(semaphore);
                if (contractSemaphore != nullptr)
                {
                    contractSemaphore->signaled = true;
                    ++contractSemaphore->waitValue;
                }
            }
        }
        NLS::Render::RHIQueueOperationResult SubmitChecked(
            const NLS::Render::RHISubmitDesc& submitDesc) override
        {
            Submit(submitDesc);
            auto result = nextSubmitResult;
            if (result.Succeeded() && submitDesc.signalFence != nullptr)
            {
                std::dynamic_pointer_cast<ContractFence>(submitDesc.signalFence)->signaled = true;
                result.frameFenceSignalQueued = true;
            }
            return result;
        }
        void Present(const NLS::Render::RHIPresentDesc& presentDesc) override
        {
            ++presentCalls;
            lastPresentDesc = presentDesc;
        }
        NLS::Render::RHIQueueOperationResult PresentChecked(
            const NLS::Render::RHIPresentDesc& presentDesc) override
        {
            Present(presentDesc);
            auto result = nextPresentResult;
            if (result.Succeeded() && presentDesc.signalFence != nullptr)
            {
                std::dynamic_pointer_cast<ContractFence>(presentDesc.signalFence)->signaled = true;
                result.frameFenceSignalQueued = true;
            }
            return result;
        }

        size_t submitCalls = 0u;
        size_t presentCalls = 0u;
        NLS::Render::RHISubmitDesc lastSubmitDesc {};
        NLS::Render::RHIPresentDesc lastPresentDesc {};
        NLS::Render::RHIQueueOperationResult nextSubmitResult {};
        NLS::Render::RHIQueueOperationResult nextPresentResult {};
    };

    class CountingContractPass final : public NLS::Render::ARenderPass
    {
    public:
        explicit CountingContractPass(NLS::Render::CompositeRenderer& renderer)
            : ARenderPass(renderer)
        {
        }

        void OnBeginFrame(const NLS::Render::FrameDescriptor&) override
        {
            ++beginFrameCalls;
        }

        void OnEndFrame() override
        {
            ++endFrameCalls;
        }

        void Draw(PipelineState) override
        {
            ++drawCalls;
        }

        uint32_t beginFrameCalls = 0u;
        uint32_t endFrameCalls = 0u;
        uint32_t drawCalls = 0u;
    };

    class ContractUploadContext final : public NLS::Render::UploadContext
    {
    public:
        void BeginFrame(uint64_t) override {}
        void EndFrame(uint64_t) override {}
        NLS::Render::UploadAllocation Allocate(size_t, size_t, std::string) override { return {}; }
        NLS::Render::UploadBatchSubmission SubmitUploadBatch(
			NLS::Render::RHICommandBuffer& commandBuffer,
			const NLS::Render::UploadBatchRequest& request) override
		{
			++submitBatchCalls;
			lastBatchCommandBuffer = &commandBuffer;
            lastBatchCompletionFence = request.completionFence;
            lastBatchTextureUploadCount = request.textureUploads.size();
            if (!request.textureUploads.empty())
                CaptureTextureRequest(request.textureUploads.front());
            if (onSubmitTexture)
                onSubmitTexture();
            return nextBatchSubmission;
        }
        NLS::Render::UploadSubmission SubmitUploadBuffer(
            NLS::Render::RHICommandBuffer&,
            const NLS::Render::UploadBufferRequest&) override
        {
            return {};
        }
        NLS::Render::UploadSubmission SubmitUploadTexture(
            NLS::Render::RHICommandBuffer&,
            const NLS::Render::UploadTextureRequest& request) override
        {
            ++submitTextureCalls;
            CaptureTextureRequest(request);
            if (onSubmitTexture)
                onSubmitTexture();
            return nextTextureSubmission;
        }
        bool UploadBuffer(NLS::Render::RHICommandBuffer&, const NLS::Render::UploadBufferRequest&) override
        {
            return false;
        }
        bool UploadTexture(NLS::Render::RHICommandBuffer&, const NLS::Render::UploadTextureRequest&) override
        {
            return false;
        }
        void CollectGarbage(uint64_t) override {}

        void CaptureTextureRequest(const NLS::Render::UploadTextureRequest& request)
        {
            lastTextureDestination = request.destination;
            lastTextureDataSize = request.dataSize;
            lastTextureMipLevel = request.mipLevel;
            lastTextureArrayLayer = request.arrayLayer;
            lastTextureRowPitch = request.rowPitch;
            lastTextureSlicePitch = request.slicePitch;
            lastTextureExtent = request.extent;
        }

        size_t submitBatchCalls = 0u;
        size_t submitTextureCalls = 0u;
        size_t lastBatchTextureUploadCount = 0u;
		NLS::Render::RHICommandBuffer* lastBatchCommandBuffer = nullptr;
        std::shared_ptr<NLS::Render::RHIFence> lastBatchCompletionFence;
        std::shared_ptr<NLS::Render::RHITexture> lastTextureDestination;
        size_t lastTextureDataSize = 0u;
        uint32_t lastTextureMipLevel = 0u;
        uint32_t lastTextureArrayLayer = 0u;
        uint32_t lastTextureRowPitch = 0u;
        uint32_t lastTextureSlicePitch = 0u;
        NLS::Render::RHIExtent3D lastTextureExtent {};
        std::function<void()> onSubmitTexture;
        NLS::Render::UploadBatchSubmission nextBatchSubmission;
        NLS::Render::UploadSubmission nextTextureSubmission;
    };

    class BaseQueueContract final : public NLS::Render::RHIQueue
    {
    public:
        std::string_view GetDebugName() const override { return "BaseQueueContract"; }
        NLS::Render::QueueType GetType() const override { return NLS::Render::QueueType::Graphics; }
        void Submit(const NLS::Render::RHISubmitDesc&) override { ++submitCalls; }
        void Present(const NLS::Render::RHIPresentDesc&) override { ++presentCalls; }

        size_t submitCalls = 0u;
        size_t presentCalls = 0u;
    };

    class ContractSwapchain final : public NLS::Render::RHISwapchain
    {
    public:
        ContractSwapchain()
            : backbufferView(std::make_shared<ContractTextureView>())
        {
            m_desc.width = 800u;
            m_desc.height = 600u;
        }

        explicit ContractSwapchain(std::weak_ptr<NLS::Render::RHITextureView> trackedView)
            : ContractSwapchain()
        {
            this->trackedView = std::move(trackedView);
        }

        std::string_view GetDebugName() const override { return "ContractSwapchain"; }
        const NLS::Render::SwapchainDesc& GetDesc() const override { return m_desc; }
        uint32_t GetImageCount() const override { return 2u; }
        std::optional<NLS::Render::RHIAcquiredImage> AcquireNextImage(
            const std::shared_ptr<NLS::Render::RHISemaphore>&,
            const std::shared_ptr<NLS::Render::RHIFence>&) override
        {
            ++acquireCalls;
            return NLS::Render::RHIAcquiredImage{ acquiredImageIndex, backbufferView, false };
        }
        std::shared_ptr<NLS::Render::RHITextureView> GetBackbufferView(uint32_t index) override
        {
            lastBackbufferIndex = index;
            return backbufferView;
        }
        bool Resize(uint32_t width, uint32_t height) override
        {
            ++resizeCalls;
            resizeWidth = width;
            resizeHeight = height;
            trackedViewReleasedBeforeResize = trackedView.expired();
            fenceWaitsObservedAtResize = observedFence != nullptr ? observedFence->waitCalls : 0u;
            commandResetsObservedAtResize = observedCommandBuffer != nullptr ? observedCommandBuffer->resetCalls : 0u;
            commandPoolResetsObservedAtResize = observedCommandPool != nullptr ? observedCommandPool->resetCalls : 0u;
            m_desc.width = width;
            m_desc.height = height;
            return true;
        }

        std::weak_ptr<NLS::Render::RHITextureView> trackedView;
        std::shared_ptr<ContractTextureView> backbufferView;
        ContractFence* observedFence = nullptr;
        ContractCommandBuffer* observedCommandBuffer = nullptr;
        ContractCommandPool* observedCommandPool = nullptr;
        size_t resizeCalls = 0u;
        size_t acquireCalls = 0u;
        size_t fenceWaitsObservedAtResize = 0u;
        size_t commandResetsObservedAtResize = 0u;
        size_t commandPoolResetsObservedAtResize = 0u;
        uint32_t acquiredImageIndex = 1u;
        uint32_t lastBackbufferIndex = 0u;
        uint32_t resizeWidth = 0u;
        uint32_t resizeHeight = 0u;
        bool trackedViewReleasedBeforeResize = false;

    private:
        NLS::Render::SwapchainDesc m_desc {};
    };

    class ContractTextureStaging final : public NLS::Render::UploadBackend
    {
    public:
        uint32_t TextureRowAlignment() const override { return 256u; }
        uint32_t TextureSliceAlignment() const override { return 512u; }
        std::shared_ptr<NLS::Render::RHIBuffer> CreateStagingBuffer(
            const void* data, size_t size, std::string) override
        {
            const auto* begin = static_cast<const uint8_t*>(data);
            bytes.assign(begin, begin + size);
            NLS::Render::RHIBufferDesc desc;
            desc.size = size;
            desc.usage = NLS::Render::BufferUsageFlags::CopySrc;
            desc.memoryUsage = NLS::Render::MemoryUsage::CPUToGPU;
            return std::make_shared<ContractBuffer>(desc);
        }

        std::vector<uint8_t> bytes;
    };

    class ContractDevice final : public NLS::Render::RHIDevice
    {
    public:
        using NLS::Render::RHIDevice::CreateBuffer;
        using NLS::Render::RHIDevice::CreateTexture;

        ContractDevice()
            : m_adapter(std::make_shared<ContractAdapter>())
            , m_queue(std::make_shared<ContractQueue>())
        {
            m_nativeDeviceInfo.backend = NLS::Render::NativeBackendType::DX12;
            m_capabilities.backendReady = true;
            m_capabilities.supportsGraphics = true;
            m_capabilities.supportsCompute = true;
            m_capabilities.supportsSwapchain = true;
            m_capabilities.supportsCurrentSceneRenderer = true;
            m_capabilities.supportsOffscreenFramebuffers = true;
            m_capabilities.supportsMultiRenderTargets = true;
            m_capabilities.supportsExplicitBarriers = true;
            m_capabilities.supportsCentralizedDescriptorManagement = true;
            m_capabilities.supportsPipelineStateCache = true;
        }

        std::shared_ptr<ContractTextureStaging> staging;
        std::shared_ptr<NLS::Render::UploadBackend> CreateUploadBackend() override { return staging; }
        std::string_view GetDebugName() const override { return "ContractDevice"; }
        const std::shared_ptr<NLS::Render::RHIAdapter>& GetAdapter() const override { return m_adapter; }
        const NLS::Render::RHIDeviceCapabilities& GetCapabilities() const override { return m_capabilities; }
        NLS::Render::NativeRenderDeviceInfo GetNativeDeviceInfo() const override { return m_nativeDeviceInfo; }
        bool IsBackendReady() const override { return true; }
        std::shared_ptr<NLS::Render::RHIQueue> GetQueue(NLS::Render::QueueType) override
        {
            return m_queue;
        }
        std::shared_ptr<NLS::Render::RHISwapchain> CreateSwapchain(
            const NLS::Render::SwapchainDesc&) override
        {
            return nullptr;
        }
        std::shared_ptr<NLS::Render::RHIBuffer> CreateBuffer(
            const NLS::Render::RHIBufferDesc& desc,
            const NLS::Render::RHIBufferUploadDesc&) override
        {
            return std::make_shared<ContractBuffer>(desc);
        }
        std::shared_ptr<NLS::Render::RHITexture> CreateTexture(
            const NLS::Render::RHITextureDesc& desc,
            const NLS::Render::RHITextureUploadDesc&) override
        {
            auto texture = std::make_shared<ContractTexture>(desc);
            lastCreatedTexture = texture;
            return texture;
        }
        std::shared_ptr<NLS::Render::RHITextureView> CreateTextureView(
            const std::shared_ptr<NLS::Render::RHITexture>& texture,
            const NLS::Render::RHITextureViewDesc& desc) override
        {
            ++createTextureViewCalls;
            if (failTextureViewCreation)
                return nullptr;
            return std::make_shared<ContractTextureView>(texture, desc);
        }
        std::shared_ptr<NLS::Render::RHISampler> CreateSampler(
            const NLS::Render::SamplerDesc&,
            std::string = {}) override
        {
            return nullptr;
        }
        std::shared_ptr<NLS::Render::RHIBindingLayout> CreateBindingLayout(
            const NLS::Render::RHIBindingLayoutDesc&) override
        {
            return nullptr;
        }
        std::shared_ptr<NLS::Render::RHIBindingSet> CreateBindingSet(
            const NLS::Render::RHIBindingSetDesc&) override
        {
            return nullptr;
        }
        std::shared_ptr<NLS::Render::RHIPipelineLayout> CreatePipelineLayout(
            const NLS::Render::RHIPipelineLayoutDesc&) override
        {
            return nullptr;
        }
        std::shared_ptr<NLS::Render::RHIShaderModule> CreateShaderModule(
            const NLS::Render::RHIShaderModuleDesc&) override
        {
            return nullptr;
        }
        std::shared_ptr<NLS::Render::RHIGraphicsPipeline> CreateGraphicsPipeline(
            const NLS::Render::RHIGraphicsPipelineDesc&) override
        {
            return nullptr;
        }
        std::shared_ptr<NLS::Render::RHIComputePipeline> CreateComputePipeline(
            const NLS::Render::RHIComputePipelineDesc&) override
        {
            return nullptr;
        }
        std::shared_ptr<NLS::Render::RHICommandPool> CreateCommandPool(
            NLS::Render::QueueType,
            std::string = {}) override
        {
            auto commandPool = std::make_shared<ContractCommandPool>();
            commandPool->commandBuffer = std::make_shared<ContractCommandBuffer>();
            return commandPool;
        }
        std::shared_ptr<NLS::Render::RHIFence> CreateFence(std::string = {}) override
        {
            return std::make_shared<ContractFence>();
        }
        std::shared_ptr<NLS::Render::RHISemaphore> CreateSemaphore(std::string = {}) override
        {
            return std::make_shared<ContractSemaphore>();
        }
        void ReadPixels(
            const std::shared_ptr<NLS::Render::RHITexture>& texture,
            uint32_t,
            uint32_t,
            uint32_t,
            uint32_t,
            NLS::Render::EPixelDataFormat,
            NLS::Render::EPixelDataType,
            void*) override
        {
            lastReadPixelsTexture = texture;
        }
        NLS::Render::RHIReadbackResult BeginReadPixels(
            const std::shared_ptr<NLS::Render::RHITexture>& texture,
            uint32_t,
            uint32_t,
            uint32_t,
            uint32_t,
            NLS::Render::EPixelDataFormat,
            NLS::Render::EPixelDataType,
            void*) override
        {
            ++beginReadPixelsCalls;
            lastReadPixelsTexture = texture;
            return nextBeginReadPixelsResult;
        }

        std::shared_ptr<ContractQueue> GetContractQueue() const { return m_queue; }

        size_t beginReadPixelsCalls = 0u;
        size_t createTextureViewCalls = 0u;
        bool failTextureViewCreation = false;
        std::weak_ptr<NLS::Render::RHITexture> lastCreatedTexture;
        std::shared_ptr<NLS::Render::RHITexture> lastReadPixelsTexture;
        NLS::Render::RHIReadbackResult nextBeginReadPixelsResult {
            NLS::Render::RHIReadbackStatusCode::Success,
            {},
            std::make_shared<ContractCompletionToken>(NLS::Render::RHICompletionStatus{
                NLS::Render::RHICompletionStatusCode::Success,
                {}
            })
        };

    private:
        std::shared_ptr<NLS::Render::RHIAdapter> m_adapter;
        std::shared_ptr<ContractQueue> m_queue;
        NLS::Render::NativeRenderDeviceInfo m_nativeDeviceInfo {};
        NLS::Render::RHIDeviceCapabilities m_capabilities {};
    };

    class BaseReadbackContractDevice final : public NLS::Render::RHIDevice
    {
    public:
        BaseReadbackContractDevice()
            : m_adapter(std::make_shared<ContractAdapter>())
        {
        }

        std::string_view GetDebugName() const override { return "BaseReadbackContractDevice"; }
        const std::shared_ptr<NLS::Render::RHIAdapter>& GetAdapter() const override { return m_adapter; }
        const NLS::Render::RHIDeviceCapabilities& GetCapabilities() const override { return m_capabilities; }
        NLS::Render::NativeRenderDeviceInfo GetNativeDeviceInfo() const override { return {}; }
        bool IsBackendReady() const override { return true; }
        std::shared_ptr<NLS::Render::RHIQueue> GetQueue(NLS::Render::QueueType) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHISwapchain> CreateSwapchain(
            const NLS::Render::SwapchainDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIBuffer> CreateBuffer(
            const NLS::Render::RHIBufferDesc&,
            const NLS::Render::RHIBufferUploadDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHITexture> CreateTexture(
            const NLS::Render::RHITextureDesc&,
            const NLS::Render::RHITextureUploadDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHITextureView> CreateTextureView(
            const std::shared_ptr<NLS::Render::RHITexture>&,
            const NLS::Render::RHITextureViewDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHISampler> CreateSampler(
            const NLS::Render::SamplerDesc&,
            std::string = {}) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIBindingLayout> CreateBindingLayout(
            const NLS::Render::RHIBindingLayoutDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIBindingSet> CreateBindingSet(
            const NLS::Render::RHIBindingSetDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIPipelineLayout> CreatePipelineLayout(
            const NLS::Render::RHIPipelineLayoutDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIShaderModule> CreateShaderModule(
            const NLS::Render::RHIShaderModuleDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIGraphicsPipeline> CreateGraphicsPipeline(
            const NLS::Render::RHIGraphicsPipelineDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIComputePipeline> CreateComputePipeline(
            const NLS::Render::RHIComputePipelineDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHICommandPool> CreateCommandPool(
            NLS::Render::QueueType,
            std::string = {}) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIFence> CreateFence(std::string = {}) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHISemaphore> CreateSemaphore(std::string = {}) override { return nullptr; }
        void ReadPixels(
            const std::shared_ptr<NLS::Render::RHITexture>&,
            uint32_t,
            uint32_t,
            uint32_t,
            uint32_t,
            NLS::Render::EPixelDataFormat,
            NLS::Render::EPixelDataType,
            void*) override
        {
        }

        NLS::Render::RHIReadbackResult BeginReadPixels(
            const std::shared_ptr<NLS::Render::RHITexture>& texture,
            uint32_t x,
            uint32_t y,
            uint32_t width,
            uint32_t height,
            NLS::Render::EPixelDataFormat format,
            NLS::Render::EPixelDataType type,
            void* data) override
        {
            return NLS::Render::RHIDevice::BeginReadPixels(
                texture,
                x,
                y,
                width,
                height,
                format,
                type,
                data);
        }

        NLS::Render::RHIReadbackResult ReadPixelsChecked(
            const std::shared_ptr<NLS::Render::RHITexture>& texture,
            uint32_t x,
            uint32_t y,
            uint32_t width,
            uint32_t height,
            NLS::Render::EPixelDataFormat format,
            NLS::Render::EPixelDataType type,
            void* data) override
        {
            return NLS::Render::RHIDevice::ReadPixelsChecked(
                texture,
                x,
                y,
                width,
                height,
                format,
                type,
                data);
        }

    private:
        std::shared_ptr<NLS::Render::RHIAdapter> m_adapter;
        NLS::Render::RHIDeviceCapabilities m_capabilities {};
    };

    NLS::Render::DriverSettings MakeContractDriverSettings()
    {
        NLS::Render::DriverSettings settings;
        settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
        settings.enableExplicitRHI = false;
        settings.framesInFlight = 1u;
        return settings;
    }

    void InjectFrameFailureForTelemetry(NLS::Render::Driver& driver,
        const uint64_t failureCount, const std::string& diagnostic, const bool deviceLost = false)
    {
        auto* impl = NLS::Render::DriverTestAccess::GetImplForTesting(driver);
        ASSERT_NE(impl, nullptr);
        std::lock_guard lock(impl->frameTelemetryMutex);
        auto& telemetry = impl->frameTelemetry;
        telemetry.queueOperationFailureCount = failureCount;
        telemetry.currentFrameQueueOperationFailureCount = failureCount;
        telemetry.lastQueueOperationFailure = diagnostic;
        telemetry.currentFrameLastQueueOperationFailure = diagnostic;
        telemetry.deviceLostDetected = deviceLost;
        telemetry.deviceLostReason = deviceLost ? diagnostic : std::string{};
    }

    void InjectDriverFailureForTelemetry(NLS::Render::Driver& driver,
        const std::string& diagnostic, const bool deviceLost)
    {
        auto* impl = NLS::Render::DriverTestAccess::GetImplForTesting(driver);
        ASSERT_NE(impl, nullptr);
        std::lock_guard lock(impl->driverTelemetryMutex);
        impl->queueOperationFailureCount = 1u;
        impl->currentFrameQueueOperationFailureCount = 1u;
        impl->lastQueueOperationFailure = diagnostic;
        impl->currentFrameLastQueueOperationFailure = diagnostic;
        impl->deviceLostDetected.store(deviceLost, std::memory_order_release);
        impl->deviceLostReason = deviceLost ? diagnostic : std::string{};
    }

    bool PublishContractRenderFrame(NLS::Render::Driver& driver, bool targetsSwapchain,
        const std::shared_ptr<NLS::Render::RHIFence>& previousGpuFence = nullptr)
    {
        using namespace NLS::Render;
        ScopedLocatedDriver locatedDriver(driver);
        RenderFramePacket snapshot;
        snapshot.renderWidth = 64u;
        snapshot.renderHeight = 64u;
        snapshot.targetsSwapchain = targetsSwapchain;

        RenderScenePackage package;
        package.targetsSwapchain = targetsSwapchain;
        package.renderWidth = snapshot.renderWidth;
        package.renderHeight = snapshot.renderHeight;
        package.frameDataReady = true;
        package.objectDataReady = true;
        package.lightingDataReady = true;

        RenderPassCommandInput pass;
        pass.debugName = "ContractRenderCommandFrame";
        pass.renderWidth = snapshot.renderWidth;
        pass.renderHeight = snapshot.renderHeight;
        pass.targetsSwapchain = targetsSwapchain;
        pass.usesColorAttachment = true;
        pass.clearColor = true;
        if (!targetsSwapchain)
        {
            auto texture = std::make_shared<ContractTexture>();
            auto view = std::make_shared<ContractTextureView>(texture, RHITextureViewDesc {});
            pass.colorAttachmentViews.push_back(view);
            package.externalSceneOutputColorView = view;
            package.externalSceneOutputTextureCount = 1u;
        }
        package.passCommandInputs.push_back(pass);
        package.containsCommandInputs = true;
        package.passPlanCount = 1u;
        size_t slotIndex = 0u;
        if (!DriverRendererAccess::TryEnqueueRenderFrame(driver, snapshot,
                [package = std::move(package)](size_t) mutable { return std::move(package); }, &slotIndex))
            return false;
        if (previousGpuFence != nullptr)
            DriverTestAccess::GetImplForTesting(driver)->frameResourceSlots->RetireSlot(slotIndex, previousGpuFence);
        return DriverTestAccess::TryDrainThreadedRendering(driver);
    }
}

TEST(RenderFrameworkContractTests, SwapchainResizeContractDrainsThreadedFramesAndReleasesBackbufferBeforeResize)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);

    NLS::Render::RenderFramePacket snapshot;
    snapshot.frameId = 101u;
    snapshot.targetsSwapchain = true;
    ASSERT_TRUE(NLS::Render::DriverRendererAccess::TryEnqueueRenderFrame(driver, snapshot,
        [snapshot](size_t) { return NLS::Render::BuildRenderFramePackage(snapshot); }));

    auto retainedBackbufferView = std::make_shared<ContractTextureView>();
    std::weak_ptr<NLS::Render::RHITextureView> weakBackbufferView = retainedBackbufferView;
    auto swapchain = std::make_shared<ContractSwapchain>(weakBackbufferView);
    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto commandPool = std::make_shared<ContractCommandPool>();
    auto frameFence = std::make_shared<ContractFence>();
    commandPool->commandBuffer = commandBuffer;
    swapchain->observedFence = frameFence.get();
    swapchain->observedCommandBuffer = commandBuffer.get();
    swapchain->observedCommandPool = commandPool.get();

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.swapchainBackbufferView = retainedBackbufferView;
    frameContext.commandBuffer = commandBuffer;
    frameContext.commandPool = commandPool;
    frameContext.frameFence = frameFence;
    retainedBackbufferView.reset();
    NLS::Render::DriverTestAccess::GetImplForTesting(driver)->frameResourceSlots->RetireSlot(0u, frameFence);

    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
    driver.ResizePlatformSwapchain(1280u, 720u);

    EXPECT_EQ(swapchain->resizeCalls, 0u);
    EXPECT_FALSE(weakBackbufferView.expired());
    EXPECT_EQ(frameFence->waitCalls, 0u);

    ASSERT_TRUE(NLS::Render::DriverRendererAccess::TryDrainThreadedRendering(driver, false));

    NLS::Render::DriverTestAccess::AgePendingSwapchainResize(
        driver,
        NLS::Render::GetInteractiveSwapchainResizeDebounce());
    driver.ResizePlatformSwapchain(1280u, 720u);

    EXPECT_EQ(swapchain->resizeCalls, 1u);
    EXPECT_TRUE(swapchain->trackedViewReleasedBeforeResize);
    EXPECT_GE(swapchain->fenceWaitsObservedAtResize, 1u);
    EXPECT_GE(swapchain->commandResetsObservedAtResize, 1u);
    EXPECT_GE(swapchain->commandPoolResetsObservedAtResize, 1u);
    EXPECT_EQ(frameContext.swapchainBackbufferView, nullptr);
    EXPECT_EQ(swapchain->resizeWidth, 1280u);
    EXPECT_EQ(swapchain->resizeHeight, 720u);
}

TEST(RenderFrameworkContractTests, SwapchainResizeKeepsPendingStateWhenFrameFenceDrainFails)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    auto swapchain = std::make_shared<ContractSwapchain>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    auto backbufferView = std::make_shared<ContractTextureView>();
    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto frameFence = std::make_shared<ContractFence>();
    frameFence->signaled = false;
    frameFence->waitResult = false;

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.swapchainBackbufferView = backbufferView;
    frameContext.commandBuffer = commandBuffer;
    frameContext.frameFence = frameFence;
    NLS::Render::DriverTestAccess::GetImplForTesting(driver)->frameResourceSlots->RetireSlot(0u, frameFence);

    driver.ResizePlatformSwapchain(1440u, 900u);
    NLS::Render::DriverTestAccess::AgePendingSwapchainResize(
        driver,
        NLS::Render::GetInteractiveSwapchainResizeDebounce());
    NLS::Render::DriverUIAccess::PresentSwapchain(driver);

    EXPECT_GE(frameFence->waitCalls, 1u);
    EXPECT_GT(frameFence->lastWaitTimeoutNanoseconds, 0u);
    EXPECT_EQ(swapchain->resizeCalls, 0u);
    EXPECT_EQ(frameContext.swapchainBackbufferView, backbufferView);
    EXPECT_EQ(commandBuffer->resetCalls, 0u);
}

TEST(RenderFrameworkContractTests, ReadbackContractSeparatesBeginTokenFromCheckedWaitAndDiagnostics)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    NLS::Render::RHITextureDesc textureDesc;
    textureDesc.debugName = "ContractReadbackTexture";
    textureDesc.extent = { 4u, 4u, 1u };
    auto texture = std::make_shared<ContractTexture>(textureDesc);
    std::array<uint8_t, 16> pixels {};

    auto pendingCompletion = std::make_shared<ContractCompletionToken>(NLS::Render::RHICompletionStatus{
        NLS::Render::RHICompletionStatusCode::Pending,
        {}
    });
    explicitDevice->nextBeginReadPixelsResult = {
        NLS::Render::RHIReadbackStatusCode::Success,
        {},
        pendingCompletion
    };

    const auto beginResult = NLS::Render::DriverRendererAccess::BeginReadPixels(
        driver,
        texture,
        0u,
        0u,
        1u,
        1u,
        NLS::Render::EPixelDataFormat::RGBA,
        NLS::Render::EPixelDataType::UNSIGNED_BYTE,
        pixels.data());

    EXPECT_TRUE(beginResult.Succeeded());
    EXPECT_EQ(beginResult.completion, pendingCompletion);
    EXPECT_EQ(pendingCompletion->waitCalls, 0u);
    EXPECT_EQ(explicitDevice->lastReadPixelsTexture, texture);

    auto failedCompletion = std::make_shared<ContractCompletionToken>(NLS::Render::RHICompletionStatus{
        NLS::Render::RHICompletionStatusCode::Failed,
        "readback fence failed"
    });
    explicitDevice->nextBeginReadPixelsResult = {
        NLS::Render::RHIReadbackStatusCode::Success,
        {},
        failedCompletion
    };

    const auto checkedResult = NLS::Render::DriverRendererAccess::ReadPixelsChecked(
        driver,
        texture,
        0u,
        0u,
        1u,
        1u,
        NLS::Render::EPixelDataFormat::RGBA,
        NLS::Render::EPixelDataType::UNSIGNED_BYTE,
        pixels.data());

    EXPECT_EQ(failedCompletion->waitCalls, 1u);
    EXPECT_EQ(checkedResult.code, NLS::Render::RHIReadbackStatusCode::BackendFailure);
    EXPECT_EQ(checkedResult.message, "readback fence failed");
}

TEST(RenderFrameworkContractTests, BaseRhiDeviceReadPixelsCheckedReportsUnsupportedInsteadOfFakeSuccess)
{
    BaseReadbackContractDevice device;
    std::array<uint8_t, 4> pixels {};
    auto texture = std::make_shared<ContractTexture>();

    const auto result = device.ReadPixelsChecked(
        texture,
        0u,
        0u,
        1u,
        1u,
        NLS::Render::EPixelDataFormat::RGBA,
        NLS::Render::EPixelDataType::UNSIGNED_BYTE,
        pixels.data());

    EXPECT_EQ(result.code, NLS::Render::RHIReadbackStatusCode::BackendFailure);
    EXPECT_NE(result.message.find("does not implement"), std::string::npos);
}

TEST(RenderFrameworkContractTests, BaseRhiQueueCheckedOperationsReportUnsupportedInsteadOfFakeSuccess)
{
    BaseQueueContract queue;

    const auto submitResult = queue.SubmitChecked({});
    EXPECT_EQ(submitResult.code, NLS::Render::RHIQueueOperationStatusCode::BackendFailure);
    EXPECT_NE(submitResult.message.find("does not implement"), std::string::npos);
    EXPECT_EQ(queue.submitCalls, 0u);

    const auto presentResult = queue.PresentChecked({});
    EXPECT_EQ(presentResult.code, NLS::Render::RHIQueueOperationStatusCode::BackendFailure);
    EXPECT_NE(presentResult.message.find("does not implement"), std::string::npos);
    EXPECT_EQ(queue.presentCalls, 0u);
}

TEST(RenderFrameworkContractTests, QueueCheckedSubmissionAndPresentExposeStatus)
{
    ContractQueue queue;

    const auto submitResult = queue.SubmitChecked({});
    EXPECT_TRUE(submitResult.Succeeded());
    EXPECT_EQ(queue.submitCalls, 1u);

    const auto presentResult = queue.PresentChecked({});
    EXPECT_TRUE(presentResult.Succeeded());
    EXPECT_EQ(queue.presentCalls, 1u);
}

TEST(RenderFrameworkContractTests, BaseDepthStencilViewRejectsReadOnlyFallbackToWritableHandle)
{
    WritableOnlyDepthStencilTextureView view;
    auto& baseView = static_cast<NLS::Render::RHITextureView&>(view);

    const auto writableHandle = baseView.GetNativeDepthStencilView(
        NLS::Render::RHIDepthStencilViewAccess::ReadWrite);
    ASSERT_EQ(writableHandle.handle, &view);

    const auto readOnlyDepthStencilHandle = baseView.GetNativeDepthStencilView(
        NLS::Render::RHIDepthStencilViewAccess::ReadOnlyDepthStencil);

    EXPECT_EQ(readOnlyDepthStencilHandle.handle, nullptr);
}

TEST(RenderFrameworkContractTests, QueueOperationFailuresAreExposedThroughDriverTelemetry)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    auto swapchain = std::make_shared<ContractSwapchain>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto frameFence = std::make_shared<ContractFence>();
    auto imageAcquiredSemaphore = std::make_shared<ContractSemaphore>();
    auto renderFinishedSemaphore = std::make_shared<ContractSemaphore>();

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = commandBuffer;
    frameContext.frameFence = frameFence;
    frameContext.imageAcquiredSemaphore = imageAcquiredSemaphore;
    frameContext.renderFinishedSemaphore = renderFinishedSemaphore;

    const auto queue = explicitDevice->GetContractQueue();
    queue->nextSubmitResult = {
        NLS::Render::RHIQueueOperationStatusCode::BackendFailure,
        "submit failed for telemetry"
    };
    queue->nextPresentResult = {
        NLS::Render::RHIQueueOperationStatusCode::BackendFailure,
        "present failed for telemetry"
    };

    ASSERT_TRUE(PublishContractRenderFrame(driver, true));
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));

    const auto telemetry = NLS::Render::DriverRendererAccess::GetThreadedFrameTelemetry(driver);
    EXPECT_EQ(queue->submitCalls, 1u);
    EXPECT_EQ(queue->presentCalls, 0u);
    EXPECT_EQ(telemetry.queueOperationFailureCount, 1u);
    EXPECT_NE(telemetry.lastQueueOperationFailure.find("submit failed for telemetry"), std::string::npos);
}

TEST(RenderFrameworkContractTests, MeshContentRevisionChangesWhenGeometryBuffersChange)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    ScopedLocatedDriver locatedDriver(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    std::vector<NLS::Render::Vertex> vertices(3u);
    vertices[0].position[0] = 0.0f;
    vertices[1].position[0] = 1.0f;
    vertices[2].position[1] = 1.0f;

    NLS::Render::Mesh mesh(
        vertices,
        {},
        0u,
        NLS::Render::MeshBufferUploadMode::CpuToGpu,
        {{0.0f, 0.0f, 0.0f}, 1.0f});

    const auto initialRevision = mesh.GetContentRevision();
    const auto mutationEpochBeforeUpdate = NLS::Render::Mesh::GetGlobalMutationEpoch();

    vertices[0].position[0] = 2.0f;
    ASSERT_TRUE(mesh.UpdateVertices(
        vertices,
        {{0.0f, 0.0f, 0.0f}, 2.0f}));
    const auto updatedRevision = mesh.GetContentRevision();
    EXPECT_GT(updatedRevision, initialRevision)
        << "Selection-outline mask reuse must be able to detect in-place mesh buffer updates.";
    EXPECT_GT(NLS::Render::Mesh::GetGlobalMutationEpoch(), mutationEpochBeforeUpdate)
        << "Scene mesh updates must invalidate trusted scene resource snapshots.";

    const auto mutationEpochBeforeTransientUpdate = NLS::Render::Mesh::GetGlobalMutationEpoch();
    vertices[0].position[0] = 3.0f;
    ASSERT_TRUE(mesh.UpdateVerticesTransient(
        vertices,
        {{0.0f, 0.0f, 0.0f}, 3.0f}));
    const auto transientRevision = mesh.GetContentRevision();
    EXPECT_GT(transientRevision, updatedRevision);
    EXPECT_EQ(NLS::Render::Mesh::GetGlobalMutationEpoch(), mutationEpochBeforeTransientUpdate)
        << "Renderer-owned transient geometry must not invalidate unrelated scene fast paths.";

    std::vector<uint32_t> indices{0u, 1u, 2u};
    mesh.Reload(
        vertices,
        indices,
        0u,
        NLS::Render::MeshBufferUploadMode::GpuOnly,
        {{0.0f, 0.0f, 0.0f}, 3.0f});
    EXPECT_GT(mesh.GetContentRevision(), transientRevision)
        << "Asset hot reload can keep the Mesh pointer stable while replacing geometry content.";
    EXPECT_GT(NLS::Render::Mesh::GetGlobalMutationEpoch(), mutationEpochBeforeUpdate)
        << "Asset hot reload must invalidate trusted scene resource snapshots.";
}

TEST(RenderFrameworkContractTests, RenderCommandFrameFenceWaitUsesBoundedDriverPolicy)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    auto swapchain = std::make_shared<ContractSwapchain>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto frameFence = std::make_shared<ContractFence>();
    auto imageAcquiredSemaphore = std::make_shared<ContractSemaphore>();
    auto renderFinishedSemaphore = std::make_shared<ContractSemaphore>();

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = commandBuffer;
    frameContext.frameFence = frameFence;
    frameContext.imageAcquiredSemaphore = imageAcquiredSemaphore;
    frameContext.renderFinishedSemaphore = renderFinishedSemaphore;

    ASSERT_TRUE(PublishContractRenderFrame(driver, true, frameFence));
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));

    EXPECT_EQ(frameFence->waitCalls, 1u);
    EXPECT_GT(frameFence->lastWaitTimeoutNanoseconds, 0u);
}

TEST(RenderFrameworkContractTests, RenderCommandFrameDoesNotReuseResourcesWhenFenceWaitFails)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    auto swapchain = std::make_shared<ContractSwapchain>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto commandPool = std::make_shared<ContractCommandPool>();
    auto frameFence = std::make_shared<ContractFence>();
    auto imageAcquiredSemaphore = std::make_shared<ContractSemaphore>();
    auto renderFinishedSemaphore = std::make_shared<ContractSemaphore>();
    frameFence->waitResult = false;

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = commandBuffer;
    frameContext.commandPool = commandPool;
    frameContext.frameFence = frameFence;
    frameContext.imageAcquiredSemaphore = imageAcquiredSemaphore;
    frameContext.renderFinishedSemaphore = renderFinishedSemaphore;

    ASSERT_TRUE(PublishContractRenderFrame(driver, true, frameFence));
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));

    EXPECT_EQ(frameFence->waitCalls, 1u);
    EXPECT_EQ(frameFence->resetCalls, 0u);
    EXPECT_EQ(imageAcquiredSemaphore->resetCalls, 0u);
    EXPECT_EQ(renderFinishedSemaphore->resetCalls, 0u);
    EXPECT_EQ(commandPool->resetCalls, 0u);
    EXPECT_EQ(commandBuffer->resetCalls, 0u);
    EXPECT_EQ(commandBuffer->beginCalls, 0u);
    EXPECT_EQ(swapchain->acquireCalls, 0u);
    EXPECT_FALSE(frameContext.hasAcquiredSwapchainImage);
    EXPECT_EQ(frameContext.swapchainBackbufferView, nullptr);
}

TEST(RenderFrameworkContractTests, RendererFrameAbortsGpuWorkWhenRenderCommandFenceWaitFails)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    auto swapchain = std::make_shared<ContractSwapchain>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);
    NLS::Core::ServiceLocator::Provide(driver);

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto commandPool = std::make_shared<ContractCommandPool>();
    auto frameFence = std::make_shared<ContractFence>();
    auto imageAcquiredSemaphore = std::make_shared<ContractSemaphore>();
    auto renderFinishedSemaphore = std::make_shared<ContractSemaphore>();
    frameFence->waitResult = false;
    commandPool->commandBuffer = commandBuffer;

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = commandBuffer;
    frameContext.commandPool = commandPool;
    frameContext.frameFence = frameFence;
    frameContext.imageAcquiredSemaphore = imageAcquiredSemaphore;
    frameContext.renderFinishedSemaphore = renderFinishedSemaphore;

    NLS::Render::CompositeRenderer renderer(driver);
    auto& pass = renderer.AddPass<CountingContractPass>(
        "CountingContractPass",
        NLS::Render::ERenderPassOrder::Opaque);
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;

    ASSERT_NO_THROW(renderer.BeginFrame(frameDescriptor));
    EXPECT_TRUE(renderer.IsFrameActive());
    EXPECT_TRUE(renderer.IsDrawing());
    EXPECT_EQ(pass.beginFrameCalls, 1u);
    EXPECT_EQ(NLS::Render::DriverRendererAccess::GetActiveExplicitCommandBuffer(driver), nullptr);
    EXPECT_EQ(frameFence->waitCalls, 0u);
    EXPECT_EQ(frameFence->resetCalls, 0u);
    EXPECT_EQ(commandPool->resetCalls, 0u);
    EXPECT_EQ(commandBuffer->resetCalls, 0u);
    EXPECT_EQ(commandBuffer->beginCalls, 0u);
    EXPECT_EQ(swapchain->acquireCalls, 0u);

    renderer.DrawFrame();
    EXPECT_EQ(pass.drawCalls, 1u);

    ASSERT_NO_THROW(renderer.EndFrame());
    NLS::Render::DriverTestAccess::GetImplForTesting(driver)->frameResourceSlots->RetireSlot(0u, frameFence);
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));
    EXPECT_EQ(frameFence->waitCalls, 1u);
    EXPECT_EQ(frameFence->resetCalls, 0u);
    EXPECT_EQ(commandPool->resetCalls, 0u);
    EXPECT_EQ(commandBuffer->resetCalls, 0u);
    EXPECT_EQ(commandBuffer->beginCalls, 0u);
    EXPECT_EQ(swapchain->acquireCalls, 0u);
    ASSERT_TRUE(renderer.IsFrameInfoValid());
    const auto frameInfo = renderer.GetFrameInfo();
    EXPECT_EQ(frameInfo.batchCount, 0u);
    EXPECT_EQ(frameInfo.instanceCount, 0u);
    EXPECT_EQ(frameInfo.polyCount, 0u);
    EXPECT_EQ(frameInfo.vertexCount, 0u);
    EXPECT_EQ(explicitDevice->GetContractQueue()->submitCalls, 0u);
    EXPECT_EQ(explicitDevice->GetContractQueue()->presentCalls, 0u);
    NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();
}

TEST(RenderFrameworkContractTests, RendererFrameSkipsWhenBackgroundPreviewOwnsGlobalFrame)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    NLS::Render::CompositeRenderer renderer(driver);
    auto& pass = renderer.AddPass<CountingContractPass>(
        "CountingContractPass",
        NLS::Render::ERenderPassOrder::Opaque);
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;

    ASSERT_TRUE(NLS::Render::ABaseRenderer::TryBeginGlobalFrameForBackgroundPreview());
    ASSERT_NO_THROW(renderer.BeginFrame(frameDescriptor));
    EXPECT_FALSE(renderer.IsFrameActive());
    EXPECT_FALSE(renderer.IsDrawing());
    EXPECT_EQ(pass.beginFrameCalls, 0u);

    ASSERT_NO_THROW(renderer.DrawFrame());
    EXPECT_EQ(pass.drawCalls, 0u);
    ASSERT_NO_THROW(renderer.EndFrame());
    EXPECT_EQ(pass.endFrameCalls, 0u);
    EXPECT_FALSE(renderer.IsFrameActive());

    EXPECT_FALSE(NLS::Render::ABaseRenderer::TryBeginGlobalFrameForBackgroundPreview())
        << "An inactive foreground frame must not release the background preview's global frame lock.";
    NLS::Render::ABaseRenderer::EndGlobalFrameForBackgroundPreview();
    ASSERT_TRUE(NLS::Render::ABaseRenderer::TryBeginGlobalFrameForBackgroundPreview());
    NLS::Render::ABaseRenderer::EndGlobalFrameForBackgroundPreview();
}

TEST(RenderFrameworkContractTests, BackgroundPreviewBeginFrameRunsCompositeFrameLifecycle)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    NLS::Render::CompositeRenderer renderer(driver);
    auto& pass = renderer.AddPass<CountingContractPass>(
        "CountingContractPass",
        NLS::Render::ERenderPassOrder::Opaque);

    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frameDescriptor;
    frameDescriptor.renderWidth = 64u;
    frameDescriptor.renderHeight = 64u;
    frameDescriptor.camera = &camera;

    ASSERT_TRUE(NLS::Render::ABaseRenderer::TryBeginGlobalFrameForBackgroundPreview());
    ASSERT_NO_THROW(renderer.BeginFrameForBackgroundPreview(frameDescriptor));
    EXPECT_TRUE(renderer.IsFrameActive());
    EXPECT_EQ(pass.beginFrameCalls, 1u);
    ASSERT_NO_THROW(renderer.DrawFrame());
    EXPECT_EQ(pass.drawCalls, 1u);
    ASSERT_NO_THROW(renderer.EndFrame());
    EXPECT_EQ(pass.endFrameCalls, 1u);
    NLS::Render::ABaseRenderer::EndGlobalFrameForBackgroundPreview();
}

TEST(RenderFrameworkContractTests, UiRgba8TextureUploadUsesActiveUiCommandBufferAndPublishesAfterCompletion)
{
    using namespace NLS::Render;

    DriverImpl impl;
    impl.explicitDevice = std::make_shared<ContractDevice>();
    impl.pendingUiRgba8TextureUploads.push_back({
        17u,
        2u,
        1u,
        {
            255u, 0u, 0u, 255u,
            0u, 255u, 0u, 255u,
        },
        "ContractThumbnailUpload"
    });

	auto frameCommandBuffer = std::make_shared<ContractCommandBuffer>();
	auto uiCommandBuffer = std::make_shared<ContractCommandBuffer>();
    auto uploadContext = std::make_shared<ContractUploadContext>();
    auto completion = std::make_shared<ContractCompletionToken>(RHICompletionStatus{
        RHICompletionStatusCode::Pending,
        "upload still queued"
    });
    uploadContext->nextBatchSubmission.accepted = true;
    uploadContext->nextBatchSubmission.acceptedTextureUploads = 1u;
    uploadContext->nextBatchSubmission.completion = completion;

    RHIFrameContext frameContext;
	frameContext.commandBuffer = frameCommandBuffer;
    frameContext.uploadContext = uploadContext;
    frameContext.frameFence = std::make_shared<ContractFence>();

	EXPECT_EQ(Detail::RecordPendingUiRgba8TextureUploads(impl, frameContext, *uiCommandBuffer), 1u);
	EXPECT_EQ(uploadContext->submitBatchCalls, 1u);
	EXPECT_EQ(uploadContext->lastBatchCommandBuffer, uiCommandBuffer.get())
		<< "UI thumbnail uploads must be recorded into the command buffer that owns the active UI overlay pass.";
    EXPECT_EQ(uploadContext->submitTextureCalls, 0u);
    EXPECT_EQ(uploadContext->lastBatchTextureUploadCount, 1u);
    EXPECT_EQ(uploadContext->lastBatchCompletionFence, frameContext.frameFence);
    ASSERT_NE(uploadContext->lastTextureDestination, nullptr);
    EXPECT_EQ(uploadContext->lastTextureDataSize, 256u);
    EXPECT_EQ(uploadContext->lastTextureMipLevel, 0u);
    EXPECT_EQ(uploadContext->lastTextureArrayLayer, 0u);
    EXPECT_EQ(uploadContext->lastTextureRowPitch, 256u);
    EXPECT_EQ(uploadContext->lastTextureSlicePitch, 256u);
    EXPECT_EQ(uploadContext->lastTextureExtent.width, 2u);
    EXPECT_EQ(uploadContext->lastTextureExtent.height, 1u);
    EXPECT_EQ(uploadContext->lastTextureExtent.depth, 1u);
    EXPECT_TRUE(impl.completedUiRgba8TextureUploads.empty())
        << "UI thumbnails must not publish a texture view before the RHI upload completion token succeeds.";

    completion->SetStatus({
        RHICompletionStatusCode::Success,
        {}
    });

	EXPECT_EQ(Detail::RecordPendingUiRgba8TextureUploads(impl, frameContext, *uiCommandBuffer), 0u);
    auto completed = impl.completedUiRgba8TextureUploads.find(17u);
    ASSERT_NE(completed, impl.completedUiRgba8TextureUploads.end());
    EXPECT_TRUE(completed->second.success);
    EXPECT_NE(completed->second.textureView, nullptr);
    EXPECT_EQ(completed->second.width, 2u);
    EXPECT_EQ(completed->second.height, 1u);
}

TEST(RenderFrameworkContractTests, UiRgba8TextureUploadsShareSubmissionAndCancelIndependently)
{
    using namespace NLS::Render;
    DriverImpl impl;
    impl.explicitDevice = std::make_shared<ContractDevice>();
    impl.pendingUiRgba8TextureUploads.push_back({1u, 1u, 1u, {1, 2, 3, 4}, "first"});
    impl.pendingUiRgba8TextureUploads.push_back({2u, 2u, 1u, {5, 6, 7, 8, 9, 10, 11, 12}, "second"});
    auto uploads = std::make_shared<ContractUploadContext>();
    auto completion = std::make_shared<ContractCompletionToken>(RHICompletionStatus{RHICompletionStatusCode::Pending, {}});
    uploads->nextBatchSubmission.accepted = true;
    uploads->nextBatchSubmission.acceptedTextureUploads = 2u;
    uploads->nextBatchSubmission.completion = completion;
    RHIFrameContext frame;
    frame.uploadContext = uploads;
    frame.frameFence = std::make_shared<ContractFence>();
    ContractCommandBuffer commands;
    ASSERT_EQ(Detail::RecordPendingUiRgba8TextureUploads(impl, frame, commands), 2u);
    EXPECT_EQ(uploads->submitBatchCalls, 1u);
    EXPECT_EQ(uploads->lastBatchTextureUploadCount, 2u);
    impl.canceledUiRgba8TextureUploadRequestIds.insert(1u);
    EXPECT_EQ(Detail::RecordPendingUiRgba8TextureUploads(impl, frame, commands), 0u);
    EXPECT_EQ(impl.recordedUiRgba8TextureUploads.size(), 2u);
    EXPECT_TRUE(impl.completedUiRgba8TextureUploads.empty());
    completion->SetStatus({RHICompletionStatusCode::Success, {}});
    EXPECT_EQ(Detail::RecordPendingUiRgba8TextureUploads(impl, frame, commands), 0u);
    ASSERT_EQ(impl.completedUiRgba8TextureUploads.size(), 1u);
    EXPECT_TRUE(impl.completedUiRgba8TextureUploads.at(2u).success);
    EXPECT_EQ(impl.completedUiRgba8TextureUploads.at(2u).width, 2u);
    EXPECT_TRUE(impl.canceledUiRgba8TextureUploadRequestIds.empty());
}

TEST(RenderFrameworkContractTests, UiUploadBatchRejectionIsolatesTheFailedTexture)
{
    using namespace NLS::Render;
    DriverImpl impl;
    impl.explicitDevice = std::make_shared<ContractDevice>();
    impl.pendingUiRgba8TextureUploads.push_back({11u, 1u, 1u, {1, 2, 3, 4}, "accepted"});
    impl.pendingUiRgba8TextureUploads.push_back({12u, 2u, 1u, {5, 6, 7, 8, 9, 10, 11, 12}, "rejected"});
    auto uploads = std::make_shared<ContractUploadContext>();
    uploads->onSubmitTexture = [&]
    {
        uploads->nextBatchSubmission.accepted = uploads->lastBatchTextureUploadCount == 1u && uploads->lastTextureExtent.width == 1u;
        uploads->nextBatchSubmission.diagnostic = "staging rejected";
    };
    RHIFrameContext frame;
    frame.uploadContext = uploads;
    frame.frameFence = std::make_shared<ContractFence>();
    ContractCommandBuffer commands;
    ASSERT_EQ(Detail::RecordPendingUiRgba8TextureUploads(impl, frame, commands), 1u);
    EXPECT_EQ(uploads->submitBatchCalls, 3u);
    ASSERT_EQ(impl.recordedUiRgba8TextureUploads.size(), 1u);
    EXPECT_EQ(impl.recordedUiRgba8TextureUploads.front().requestId, 11u);
    ASSERT_EQ(impl.completedUiRgba8TextureUploads.size(), 1u);
    EXPECT_FALSE(impl.completedUiRgba8TextureUploads.at(12u).success);
    EXPECT_EQ(impl.completedUiRgba8TextureUploads.at(12u).diagnostic, "staging rejected");
}

TEST(RenderFrameworkContractTests, UiRgba8TextureUploadReportsFailedCompletion)
{
    using namespace NLS::Render;

    DriverImpl impl;
    impl.explicitDevice = std::make_shared<ContractDevice>();
    impl.pendingUiRgba8TextureUploads.push_back({
        23u,
        1u,
        1u,
        {
            255u, 255u, 255u, 255u,
        },
        "ContractFailedThumbnailUpload"
    });

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto uploadContext = std::make_shared<ContractUploadContext>();
    auto completion = std::make_shared<ContractCompletionToken>(RHICompletionStatus{
        RHICompletionStatusCode::Failed,
        "upload fence failed"
    });
    uploadContext->nextBatchSubmission.accepted = true;
    uploadContext->nextBatchSubmission.acceptedTextureUploads = 1u;
    uploadContext->nextBatchSubmission.completion = completion;

    RHIFrameContext frameContext;
    frameContext.commandBuffer = commandBuffer;
    frameContext.uploadContext = uploadContext;
    frameContext.frameFence = std::make_shared<ContractFence>();

	EXPECT_EQ(Detail::RecordPendingUiRgba8TextureUploads(impl, frameContext, *commandBuffer), 1u);
    ASSERT_TRUE(impl.completedUiRgba8TextureUploads.empty());

	EXPECT_EQ(Detail::RecordPendingUiRgba8TextureUploads(impl, frameContext, *commandBuffer), 0u);
    auto completed = impl.completedUiRgba8TextureUploads.find(23u);
    ASSERT_NE(completed, impl.completedUiRgba8TextureUploads.end());
    EXPECT_FALSE(completed->second.success);
    EXPECT_EQ(completed->second.texture, nullptr);
    EXPECT_EQ(completed->second.textureView, nullptr);
    EXPECT_EQ(completed->second.diagnostic, "upload fence failed");
}

TEST(RenderFrameworkContractTests, UiThumbnailTextureUploadPreservesNativeFormatAndBlockPitch)
{
    using namespace NLS::Render;

    DriverImpl impl;
    impl.explicitDevice = std::make_shared<ContractDevice>();

    DriverImpl::PendingUiRgba8TextureUpload pending;
    pending.requestId = 31u;
    pending.width = 2u;
    pending.height = 1u;
    pending.format = TextureFormat::RGBA16F;
    pending.rowPitch = CalculateTextureRowPitch(pending.format, pending.width);
    pending.slicePitch = CalculateTextureSlicePitch(
        pending.format,
        pending.width,
        pending.height,
        1u);
    pending.rgbaPixels.resize(pending.slicePitch, 0u);
    pending.debugName = "ContractHdrThumbnailUpload";
    impl.pendingUiRgba8TextureUploads.push_back(std::move(pending));

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto uploadContext = std::make_shared<ContractUploadContext>();
    auto completion = std::make_shared<ContractCompletionToken>(RHICompletionStatus{
        RHICompletionStatusCode::Success,
        {}
    });
    uploadContext->nextBatchSubmission.accepted = true;
    uploadContext->nextBatchSubmission.acceptedTextureUploads = 1u;
    uploadContext->nextBatchSubmission.completion = completion;

    RHIFrameContext frameContext;
    frameContext.commandBuffer = commandBuffer;
    frameContext.uploadContext = uploadContext;
    frameContext.frameFence = std::make_shared<ContractFence>();

    EXPECT_EQ(Detail::RecordPendingUiRgba8TextureUploads(
        impl,
        frameContext,
        *commandBuffer), 1u);
    ASSERT_EQ(uploadContext->submitBatchCalls, 1u);
    ASSERT_NE(uploadContext->lastTextureDestination, nullptr);
    EXPECT_EQ(
        uploadContext->lastTextureDestination->GetDesc().format,
        TextureFormat::RGBA16F);
    EXPECT_EQ(uploadContext->lastTextureExtent.width, 2u);
    EXPECT_EQ(uploadContext->lastTextureExtent.height, 1u);
    EXPECT_EQ(uploadContext->lastTextureRowPitch, 256u);
    EXPECT_EQ(uploadContext->lastTextureSlicePitch, 256u);
    EXPECT_TRUE(impl.completedUiRgba8TextureUploads.empty());
}

TEST(RenderFrameworkContractTests, UiRgba8TextureUploadDoesNotSubmitWhenTextureViewCreationFails)
{
    using namespace NLS::Render;

    DriverImpl impl;
    auto explicitDevice = std::make_shared<ContractDevice>();
    explicitDevice->failTextureViewCreation = true;
    impl.explicitDevice = explicitDevice;
    impl.pendingUiRgba8TextureUploads.push_back({
        29u,
        1u,
        1u,
        {
            255u, 0u, 255u, 255u,
        },
        "ContractViewFailureThumbnailUpload"
    });

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto uploadContext = std::make_shared<ContractUploadContext>();
    auto completion = std::make_shared<ContractCompletionToken>(RHICompletionStatus{
        RHICompletionStatusCode::Pending,
        "upload would remain pending"
    });
    uploadContext->nextBatchSubmission.accepted = true;
    uploadContext->nextBatchSubmission.acceptedTextureUploads = 1u;
    uploadContext->nextBatchSubmission.completion = completion;

    RHIFrameContext frameContext;
    frameContext.commandBuffer = commandBuffer;
    frameContext.uploadContext = uploadContext;
    frameContext.frameFence = std::make_shared<ContractFence>();

	EXPECT_EQ(Detail::RecordPendingUiRgba8TextureUploads(impl, frameContext, *commandBuffer), 0u);
    EXPECT_EQ(explicitDevice->createTextureViewCalls, 1u);
    EXPECT_EQ(uploadContext->submitBatchCalls, 0u);
    EXPECT_EQ(uploadContext->submitTextureCalls, 0u)
        << "A failed texture view must stop before recording upload commands that would reference the texture.";
    auto completed = impl.completedUiRgba8TextureUploads.find(29u);
    ASSERT_NE(completed, impl.completedUiRgba8TextureUploads.end());
    EXPECT_FALSE(completed->second.success);
    EXPECT_EQ(completed->second.diagnostic, "failed to create UI RGBA8 texture view");
    EXPECT_TRUE(explicitDevice->lastCreatedTexture.expired());
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(RenderFrameworkContractTests, MeshRuntimeUploadPublishesOnlyAfterRhiPump)
{
    using namespace NLS::Render;

    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    ScopedLocatedDriver locatedDriver(driver);
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    ASSERT_NE(impl, nullptr);
    impl->explicitDevice = std::make_shared<ContractDevice>();

    MeshRuntimeUploadRequest request;
    request.vertices.resize(3u);
    request.indices = { 0u, 1u, 2u };
    request.boundingSphere.radius = 1.0f;
    request.debugName = "ContractMeshRuntimeUpload";

    const uint64_t requestId = DriverResourceAccess::RequestMeshRuntimeUpload(
        driver,
        std::move(request));
    ASSERT_NE(requestId, 0u);
    EXPECT_FALSE(DriverResourceAccess::ConsumeMeshRuntimeUploadResult(driver, requestId).ready);

    EXPECT_EQ(Detail::RecordPendingMeshRuntimeUploads(*impl), 1u);
    auto completed = DriverResourceAccess::ConsumeMeshRuntimeUploadResult(driver, requestId);
    ASSERT_TRUE(completed.ready);
    ASSERT_TRUE(completed.success) << completed.diagnostic;
    ASSERT_NE(completed.mesh, nullptr);
    EXPECT_EQ(completed.mesh->GetVertexCount(), 3u);
    EXPECT_EQ(completed.mesh->GetIndexCount(), 3u);
}

namespace
{
NLS::Render::TextureRuntimeUploadRequest MakeQueuedTexture()
{
    using namespace NLS::Render;
    TextureRuntimeUploadRequest request;
    request.desc.extent = {1u, 1u, 1u};
    request.desc.format = TextureFormat::RGBA8;
    request.desc.usage = TextureUsageFlags::Sampled;
    request.mips.push_back({0u, 1u, 1u, 4u, 4u, {20u, 40u, 60u, 255u}});
    return request;
}
} // namespace

TEST(RenderFrameworkContractTests, PreparedTextureMipsTransferToTheSubmittingFrameAndReuseAfterReset)
{
    using namespace NLS::Render;
    NLS::Base::TaskGraph graph({1u, true, true});
    ASSERT_TRUE(graph.Start());
    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    auto device = std::make_shared<ContractDevice>();
    device->staging = std::make_shared<ContractTextureStaging>();
    impl->explicitDevice = device;
    auto& frame = DriverTestAccess::EnsureFrameContext(driver, 0u);
    frame.uploadContext = CreateBackendUploadContext(device->staging);
    auto fence = std::make_shared<ContractFence>();
    frame.frameFence = fence;
    frame.frameIndex = 42u;
    frame.uploadContext->BeginFrame(frame.frameIndex);
    auto* slot = impl->frameResourceSlots->AcquireSlot(0u);
    ASSERT_NE(slot, nullptr);
    auto request = MakeQueuedTexture();
    request.desc.extent = {2u, 2u, 1u};
    request.desc.mipLevels = 2u;
    request.mips.front().level = 1u;
    request.mips.insert(request.mips.begin(), TextureRuntimeUploadMip{0u, 2u, 2u, 8u, 16u, {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u}});
    auto* saved = impl->taskGraph;
    impl->taskGraph = &graph;
    const auto id = DriverResourceAccess::RequestTextureRuntimeUpload(driver, std::move(request));
    impl->taskGraph = saved;
    const auto& pixels = device->staging->bytes;
    ASSERT_EQ(pixels.size(), 1024u);
    EXPECT_EQ(pixels[0], 1u);
    EXPECT_EQ(pixels[256], 9u);
    EXPECT_EQ(pixels[512], 20u);
    EXPECT_EQ(pixels[515], 255u);
    EXPECT_EQ(DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(driver).pendingStagingBytes, 20u);
    ContractCommandBuffer commands;
    ASSERT_EQ(Detail::RecordPendingTextureRuntimeUploads(*impl, frame, commands), 1u);
    ASSERT_EQ(commands.textureCopies.size(), 2u);
    EXPECT_EQ(commands.textureCopies[1].bufferOffset, 512u);
    EXPECT_EQ(commands.textureCopies[1].source, commands.textureCopies[0].source);
    std::weak_ptr<RHIBuffer> first = commands.textureCopies[0].source;
    auto texture = commands.textureCopies[0].destination;
    slot->retirementPending = true;
    impl->frameResourceSlots->RetireSlot(0u, fence);
    EXPECT_FALSE(Detail::ReleaseDeferredThreadedFrameScopedResourcesAfterFence(*impl, frame, 0u));
    EXPECT_FALSE(DriverResourceAccess::ConsumeTextureRuntimeUploadResult(driver, id).ready);
    fence->signaled = true;
    EXPECT_TRUE(Detail::ReleaseDeferredThreadedFrameScopedResourcesAfterFence(*impl, frame, 0u));
    EXPECT_EQ(DriverResourceAccess::ConsumeTextureRuntimeUploadResult(driver, id).texture, texture);
    commands.textureCopies.clear();
    impl->taskGraph = &graph;
    const auto nextId = DriverResourceAccess::RequestTextureRuntimeUpload(driver, MakeQueuedTexture());
    impl->taskGraph = saved;
    ASSERT_EQ(Detail::RecordPendingTextureRuntimeUploads(*impl, frame, commands), 1u);
    ASSERT_EQ(commands.textureCopies.size(), 1u);
    EXPECT_EQ(first.lock(), commands.textureCopies.front().source);
    EXPECT_EQ(fence->waitCalls, 0u);
    DriverResourceAccess::CancelTextureRuntimeUpload(driver, nextId);
}

TEST(RenderFrameworkContractTests, TexturePreparationCanBeBypassedAndCanceledWithoutWaitingForAWorker)
{
    using namespace NLS::Render;
    using namespace NLS::Base;
    TaskGraph graph({1u, false, true});
    ASSERT_TRUE(graph.Start());
    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    auto device = std::make_shared<ContractDevice>();
    device->staging = std::make_shared<ContractTextureStaging>();
    impl->explicitDevice = device;
    auto& frame = DriverTestAccess::EnsureFrameContext(driver, 0u);
    frame.uploadContext = CreateBackendUploadContext(device->staging);
    frame.frameFence = std::make_shared<ContractFence>();
    TaskDesc gate;
    gate.targetThread = NamedThread::Game;
    gate.function = [] {};
    impl->lastTexturePreparations[0] = graph.SubmitTracked(std::move(gate));
    auto* saved = impl->taskGraph;
    impl->taskGraph = &graph;
    const auto blocked = DriverResourceAccess::RequestTextureRuntimeUpload(driver, MakeQueuedTexture());
    impl->taskGraph = nullptr;
    const auto ready = DriverResourceAccess::RequestTextureRuntimeUpload(driver, MakeQueuedTexture());
    impl->taskGraph = saved;
    ContractCommandBuffer commands;
    ASSERT_EQ(Detail::RecordPendingTextureRuntimeUploads(*impl, frame, commands), 1u);
    ASSERT_EQ(impl->recordedTextureRuntimeUploads.size(), 1u);
    EXPECT_EQ(impl->recordedTextureRuntimeUploads.front().requestId, ready);
    ASSERT_EQ(impl->pendingTextureRuntimeUploads.size(), 1u);
    auto completion = impl->pendingTextureRuntimeUploads.front().preparation;
    EXPECT_FALSE(completion.IsComplete());
    DriverResourceAccess::CancelTextureRuntimeUpload(driver, blocked);
    device->staging->bytes.clear();
    ASSERT_TRUE(graph.RegisterCurrentThread(NamedThread::Game));
    graph.Pump(NamedThread::Game);
    EXPECT_EQ(completion.Wait(), TaskStatus::Succeeded);
    EXPECT_TRUE(device->staging->bytes.empty());
    EXPECT_FALSE(DriverResourceAccess::ConsumeTextureRuntimeUploadResult(driver, blocked).ready);
    EXPECT_EQ(DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(driver).canceledCount, 1u);
}

TEST(RenderFrameworkContractTests, TextureStagingFailureAndDeviceReplacementCannotPublishStaleMips)
{
    using namespace NLS::Render;
    NLS::Base::TaskGraph graph({1u, true, true});
    ASSERT_TRUE(graph.Start());
    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    auto device = std::make_shared<ContractDevice>();
    device->staging = std::make_shared<ContractTextureStaging>();
    impl->explicitDevice = device;
    auto& frame = DriverTestAccess::EnsureFrameContext(driver, 0u);
    frame.uploadContext = CreateBackendUploadContext(device->staging);
    frame.frameFence = std::make_shared<ContractFence>();
    auto invalid = MakeQueuedTexture();
    invalid.mips.front().pixels.pop_back();
    auto* saved = impl->taskGraph;
    impl->taskGraph = &graph;
    const auto failed = DriverResourceAccess::RequestTextureRuntimeUpload(driver, std::move(invalid));
    impl->taskGraph = saved;
    ContractCommandBuffer commands;
    EXPECT_EQ(Detail::RecordPendingTextureRuntimeUploads(*impl, frame, commands), 0u);
    const auto result = DriverResourceAccess::ConsumeTextureRuntimeUploadResult(driver, failed);
    EXPECT_TRUE(result.ready);
    EXPECT_FALSE(result.success);
    EXPECT_NE(result.diagnostic.find("data"), std::string::npos);
    EXPECT_TRUE(commands.textureCopies.empty());
    EXPECT_TRUE(device->staging->bytes.empty());
    impl->taskGraph = &graph;
    const auto old = DriverResourceAccess::RequestTextureRuntimeUpload(driver, MakeQueuedTexture());
    impl->taskGraph = saved;
    EXPECT_FALSE(device->staging->bytes.empty());
    DriverTestAccess::SetExplicitDevice(driver, std::make_shared<ContractDevice>());
    const auto replaced = DriverResourceAccess::ConsumeTextureRuntimeUploadResult(driver, old);
    EXPECT_TRUE(replaced.ready);
    EXPECT_FALSE(replaced.success);
    EXPECT_NE(replaced.diagnostic.find("replacement"), std::string::npos);
    EXPECT_EQ(DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(driver).pendingStagingBytes, 0u);
}

TEST(RenderFrameworkContractTests, OffscreenGraphicsFrameSubmitsTexturesWithoutAnOverlay)
{
    using namespace NLS::Render;
    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    const auto device = std::make_shared<ContractDevice>();
    DriverTestAccess::SetExplicitDevice(driver, device);
    auto& frame = DriverTestAccess::EnsureFrameContext(driver, 0u);
    auto uploads = std::make_shared<ContractUploadContext>();
    uploads->nextBatchSubmission.accepted = true;
    uploads->nextBatchSubmission.acceptedTextureUploads = 1u;
    frame.uploadContext = uploads;
    frame.frameFence = std::make_shared<ContractFence>();
    frame.commandPool = device->CreateCommandPool(QueueType::Graphics);
    frame.commandBuffer = frame.commandPool->CreateCommandBuffer("offscreen");
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    const auto id = DriverResourceAccess::RequestTextureRuntimeUpload(driver, MakeQueuedTexture());
    ASSERT_NE(id, 0u);
    ASSERT_TRUE(PublishContractRenderFrame(driver, false));
    EXPECT_EQ(uploads->submitBatchCalls, 1u);
    EXPECT_EQ(uploads->lastBatchCompletionFence, frame.frameFence);
    const auto& submitted = device->GetContractQueue()->lastSubmitDesc.commandBuffers;
    ASSERT_FALSE(submitted.empty());
    EXPECT_EQ(submitted.back().get(), uploads->lastBatchCommandBuffer);
    Detail::ReleaseDeferredThreadedFrameScopedResourcesAfterFence(*impl);
    const auto result = DriverResourceAccess::ConsumeTextureRuntimeUploadResult(driver, id);
    ASSERT_TRUE(result.ready);
    EXPECT_TRUE(result.success) << result.diagnostic;
    EXPECT_EQ(DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(driver).pendingStagingBytes, 0u);
}

TEST(RenderFrameworkContractTests, FailedOffscreenSubmissionNeverPublishesUploadedTexture)
{
    using namespace NLS::Render;
    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto device = std::make_shared<ContractDevice>();
    DriverTestAccess::SetExplicitDevice(driver, device);
    auto& frame = DriverTestAccess::EnsureFrameContext(driver, 0u);
    auto uploads = std::make_shared<ContractUploadContext>();
    uploads->nextBatchSubmission.accepted = true;
    uploads->nextBatchSubmission.acceptedTextureUploads = 1u;
    frame.uploadContext = uploads;
    frame.frameFence = std::make_shared<ContractFence>();
    frame.commandPool = device->CreateCommandPool(QueueType::Graphics);
    frame.commandBuffer = frame.commandPool->CreateCommandBuffer("offscreen");
    device->GetContractQueue()->nextSubmitResult = {RHIQueueOperationStatusCode::BackendFailure, "rejected upload frame"};
    const auto id = DriverResourceAccess::RequestTextureRuntimeUpload(driver, MakeQueuedTexture());
    ASSERT_NE(id, 0u);
    const bool drained = PublishContractRenderFrame(driver, false);
    const auto result = DriverResourceAccess::ConsumeTextureRuntimeUploadResult(driver, id);
    RhiCommandListExecutor::Get().Initialize(RhiThreadMode::None, {}, nullptr, &driver);
    EXPECT_TRUE(drained);
    EXPECT_EQ(uploads->submitBatchCalls, 1u);
    EXPECT_TRUE(result.ready);
    EXPECT_FALSE(result.success);
    EXPECT_EQ(result.texture, nullptr);
    EXPECT_FALSE(result.diagnostic.empty());
    EXPECT_EQ(DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(driver).pendingStagingBytes, 0u);
}

TEST(RenderFrameworkContractTests, TexturePumpKeepsDecodedRequestsCancelableAndResumesAfterQueueSpaceOpens)
{
    using namespace NLS::Render;
    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    ScopedLocatedDriver locatedDriver(driver);
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    impl->explicitDevice = std::make_shared<ContractDevice>();
    impl->threadedWorkersRunning = true;
    NLS::Core::TextureManager manager;
    TextureArtifactData artifact;
    artifact.width = artifact.height = 1u;
    artifact.format = TextureFormat::RGBA8;
    artifact.mips.push_back({0u, 1u, 1u, 4u, 4u, {12u, 34u, 56u, 255u}});
    const std::string waiting = "Library/Artifacts/preview/waiting";
    const std::string cancelled = "Library/Artifacts/preview/cancelled";
    const std::string completed = "Library/Artifacts/preview/completed";
    ASSERT_TRUE(manager.SubmitPreparedArtifact(completed, artifact));
    manager.PumpAsyncLoadsForPaths({completed}, 1u);
    auto& frame = DriverTestAccess::EnsureFrameContext(driver, 0u);
    auto* slot = impl->frameResourceSlots->AcquireSlot(0u);
    ASSERT_NE(slot, nullptr);
    auto context = std::make_shared<ContractUploadContext>();
    context->nextBatchSubmission.accepted = true;
    context->nextBatchSubmission.acceptedTextureUploads = 1u;
    auto fence = std::make_shared<ContractFence>();
    frame.uploadContext = context;
    frame.frameFence = fence;
    ContractCommandBuffer commands;
    ASSERT_EQ(Detail::RecordPendingTextureRuntimeUploads(*impl, frame, commands), 1u);
    slot->retirementPending = true;
    impl->frameResourceSlots->RetireSlot(0u, fence);
    fence->signaled = true;
    ASSERT_TRUE(Detail::ReleaseDeferredThreadedFrameScopedResourcesAfterFence(*impl, frame, 0u));
    std::vector<uint64_t> ids;
    for (size_t index = 0; index < TextureRuntimeUploadRequest::MaxBatchTextures * 2u; ++index)
        ids.push_back(DriverResourceAccess::RequestTextureRuntimeUpload(driver, MakeQueuedTexture()));

    ASSERT_TRUE(manager.SubmitPreparedArtifact(waiting, artifact));
    ASSERT_TRUE(manager.SubmitPreparedArtifact(cancelled, artifact));
    manager.PumpAsyncLoadsForPaths({waiting, cancelled, completed}, 4u);
    EXPECT_TRUE(manager.IsResourceRegistered(completed));
    EXPECT_TRUE(manager.IsAsyncArtifactLoadPending(waiting));
    EXPECT_EQ(DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(driver).requestedCount, ids.size() + 1u);
    manager.CancelAsyncArtifact(cancelled);
    DriverResourceAccess::CancelTextureRuntimeUpload(driver, ids.back());
    manager.PumpAsyncLoadsForPaths({waiting, cancelled}, 2u);
    EXPECT_EQ(DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(driver).requestedCount, ids.size() + 2u);
    EXPECT_FALSE(manager.IsResourceRegistered(cancelled));
    manager.CancelAsyncArtifact(waiting);
    for (size_t index = 0; index + 1u < ids.size(); ++index)
        DriverResourceAccess::CancelTextureRuntimeUpload(driver, ids[index]);
    EXPECT_EQ(DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(driver).pendingRequestCount, 0u);
    manager.UnloadResources();
}

TEST(RenderFrameworkContractTests, TextureBatchLeavesOverflowCancelableDuringRecording)
{
    using namespace NLS::Render;
    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    impl->explicitDevice = std::make_shared<ContractDevice>();
    auto& frame = DriverTestAccess::EnsureFrameContext(driver, 0u);
    auto context = std::make_shared<ContractUploadContext>();
    context->nextBatchSubmission.accepted = true;
    frame.uploadContext = context;
    auto fence = std::make_shared<ContractFence>();
    frame.frameFence = fence;
    frame.frameIndex = 37u;
    auto* slot = impl->frameResourceSlots->AcquireSlot(0u);
    ASSERT_NE(slot, nullptr);
    std::vector<uint64_t> ids;
    for (size_t i = 0; i < TextureRuntimeUploadRequest::MaxBatchTextures + 2u; ++i)
        ids.push_back(DriverResourceAccess::RequestTextureRuntimeUpload(driver, MakeQueuedTexture()));
    context->onSubmitTexture = [&]
    {
        const auto duringRecording = DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(driver);
        EXPECT_EQ(duringRecording.pendingRequestCount, 2u);
        EXPECT_EQ(duringRecording.pendingStagingBytes, ids.size() * 4u);
        DriverResourceAccess::CancelTextureRuntimeUpload(driver, ids.front());
        DriverResourceAccess::CancelTextureRuntimeUpload(driver, ids.back());
    };
    ContractCommandBuffer commands;
    ASSERT_EQ(Detail::RecordPendingTextureRuntimeUploads(*impl, frame, commands), TextureRuntimeUploadRequest::MaxBatchTextures);
    ASSERT_EQ(impl->pendingTextureRuntimeUploads.size(), 1u);
    EXPECT_EQ(impl->pendingTextureRuntimeUploads.front().requestId, ids[ids.size() - 2u]);
    slot->retirementPending = true;
    impl->frameResourceSlots->RetireSlot(0u, fence);
    EXPECT_FALSE(Detail::ReleaseDeferredThreadedFrameScopedResourcesAfterFence(*impl, frame, 0u));
    EXPECT_TRUE(impl->completedTextureRuntimeUploads.empty());
    fence->signaled = true;
    EXPECT_TRUE(Detail::ReleaseDeferredThreadedFrameScopedResourcesAfterFence(*impl, frame, 0u));
    EXPECT_FALSE(DriverResourceAccess::ConsumeTextureRuntimeUploadResult(driver, ids.front()).ready);
    EXPECT_TRUE(DriverResourceAccess::ConsumeTextureRuntimeUploadResult(driver, ids[1]).success);
    EXPECT_TRUE(impl->canceledTextureRuntimeUploadRequestIds.empty());
    EXPECT_EQ(DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(driver).canceledCount, 2u);
    EXPECT_EQ(fence->waitCalls, 0u);
}

TEST(RenderFrameworkContractTests, TextureRuntimeUploadBatchesAndPublishesAfterCompletion)
{
    using namespace NLS::Render;

    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    ScopedLocatedDriver locatedDriver(driver);
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    ASSERT_NE(impl, nullptr);
    impl->explicitDevice = std::make_shared<ContractDevice>();

    TextureRuntimeUploadRequest request;
    request.desc.extent = { 2u, 1u, 1u };
    request.desc.dimension = TextureDimension::Texture2D;
    request.desc.format = TextureFormat::RGBA8;
    request.desc.colorSpace = TextureColorSpace::SRGB;
    request.desc.mipLevels = 1u;
    request.desc.usage = TextureUsageFlags::Sampled;
    request.desc.debugName = "ContractTextureRuntimeUpload";
    request.debugName = request.desc.debugName;
    request.mips.push_back({
        0u,
        2u,
        1u,
        8u,
        8u,
        {
            255u, 0u, 0u, 255u,
            0u, 255u, 0u, 255u,
        }
    });

    const uint64_t requestId = DriverResourceAccess::RequestTextureRuntimeUpload(
        driver,
        std::move(request));
    ASSERT_NE(requestId, 0u);

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto uploadContext = std::make_shared<ContractUploadContext>();
    auto completion = std::make_shared<ContractCompletionToken>(RHICompletionStatus{
        RHICompletionStatusCode::Success,
        "upload complete"
    });
    uploadContext->nextBatchSubmission.accepted = true;
    uploadContext->nextBatchSubmission.acceptedTextureUploads = 1u;
    uploadContext->nextBatchSubmission.completion = completion;

    auto& frameContext = DriverTestAccess::EnsureFrameContext(driver, 0u);
    auto* slot = impl->frameResourceSlots->AcquireSlot(0u);
    ASSERT_NE(slot, nullptr);
    frameContext.commandBuffer = commandBuffer;
    frameContext.uploadContext = uploadContext;
    auto fence = std::make_shared<ContractFence>();
    frameContext.frameFence = fence;
    frameContext.frameIndex = 12u;
    fence->signaled = true;

    ASSERT_EQ(Detail::RecordPendingTextureRuntimeUploads(*impl, frameContext, *commandBuffer), 1u);
    EXPECT_EQ(uploadContext->submitBatchCalls, 1u);
    EXPECT_EQ(uploadContext->lastBatchTextureUploadCount, 1u);
    EXPECT_EQ(Detail::RecordPendingTextureRuntimeUploads(*impl, frameContext, *commandBuffer), 0u);
    EXPECT_FALSE(DriverResourceAccess::ConsumeTextureRuntimeUploadResult(driver, requestId).ready);
    fence->Reset();
    slot->retirementPending = true;
    impl->frameResourceSlots->RetireSlot(0u, fence);
    EXPECT_FALSE(Detail::ReleaseDeferredThreadedFrameScopedResourcesAfterFence(*impl, frameContext, 0u));
    EXPECT_FALSE(DriverResourceAccess::ConsumeTextureRuntimeUploadResult(driver, requestId).ready);
    fence->signaled = true;
    ASSERT_TRUE(Detail::ReleaseDeferredThreadedFrameScopedResourcesAfterFence(*impl, frameContext, 0u));
    const auto completed = impl->completedTextureRuntimeUploads.find(requestId);
    ASSERT_NE(completed, impl->completedTextureRuntimeUploads.end());
    EXPECT_TRUE(completed->second.success);
    EXPECT_NE(completed->second.texture, nullptr);
}

TEST(RenderFrameworkContractTests, TexturePreviewOnlySkipsHeaderForTheCurrentProjectArtifact)
{
    struct ProjectPaths
    {
        static std::string ResolveResourcePath(const std::string& path)
        {
            return (std::filesystem::current_path() / "project" / path).generic_string();
        }
    };
    constexpr auto normalize = [](const std::string& path)
    {
        return std::filesystem::path(path).lexically_normal().generic_string();
    };
    using Paths = NLS::Render::ArtifactRequestPaths<ProjectPaths, normalize>;
    const std::string key = "Library/Artifacts/ab/ab" + std::string(62u, '0');
    const auto absolute = ProjectPaths::ResolveResourcePath(key);
    const auto other = (std::filesystem::current_path() / "other" / key).generic_string();
    EXPECT_TRUE(Paths::IsPreviewArtifact(key));
    EXPECT_TRUE(Paths::IsPreviewArtifact(absolute));
    EXPECT_FALSE(Paths::IsPreviewArtifact(other));
    EXPECT_FALSE(Paths::IsPreviewArtifact(absolute + ".meta"));
    EXPECT_FALSE(Paths::IsPreviewArtifact(ProjectPaths::ResolveResourcePath("Library/Artifacts/ab/invalid")));

    const std::unordered_set<std::string> requested{key};
    const Paths paths(requested);
    EXPECT_TRUE(paths.Contains(absolute, absolute));
    EXPECT_FALSE(paths.Contains(other, other));
}

TEST(RenderFrameworkContractTests, TexturePumpRetiresOnlyRequestedUploadsWithinTheCallerBudget)
{
    using namespace NLS::Render;
    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    ScopedLocatedDriver locatedDriver(driver);
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    ASSERT_NE(impl, nullptr);
    impl->explicitDevice = std::make_shared<ContractDevice>();
    impl->threadedWorkersRunning = true;
    ASSERT_TRUE(DriverRendererAccess::IsThreadedRenderingEnabled(driver));

    NLS::Core::TextureManager manager;
    TextureArtifactData artifact;
    artifact.width = artifact.height = 1u;
    artifact.format = TextureFormat::RGBA8;
    artifact.mips.push_back({0u, 1u, 1u, 4u, 4u, {20u, 40u, 80u, 255u}});
    const std::string first = "Library/Artifacts/preview/first";
    const std::string second = "Library/Artifacts/preview/second";
    ASSERT_TRUE(manager.SubmitPreparedArtifact(first, artifact));
    ASSERT_TRUE(manager.SubmitPreparedArtifact(second, artifact));
    manager.PumpAsyncLoadsForPaths({first, second}, 2u);
    ASSERT_EQ(impl->pendingTextureRuntimeUploads.size(), 2u);

    ContractCommandBuffer commandBuffer;
    auto context = std::make_shared<ContractUploadContext>();
    context->nextBatchSubmission.accepted = true;
    context->nextBatchSubmission.acceptedTextureUploads = 2u;
    context->nextBatchSubmission.completion = std::make_shared<ContractCompletionToken>(
        RHICompletionStatus{RHICompletionStatusCode::Success, {}});
    auto& frame = DriverTestAccess::EnsureFrameContext(driver, 0u);
    auto* slot = impl->frameResourceSlots->AcquireSlot(0u);
    ASSERT_NE(slot, nullptr);
    frame.uploadContext = context;
    auto fence = std::make_shared<ContractFence>();
    frame.frameFence = fence;
    ASSERT_EQ(Detail::RecordPendingTextureRuntimeUploads(*impl, frame, commandBuffer), 2u);
    slot->retirementPending = true;
    impl->frameResourceSlots->RetireSlot(0u, fence);
    fence->signaled = true;
    ASSERT_TRUE(Detail::ReleaseDeferredThreadedFrameScopedResourcesAfterFence(*impl, frame, 0u));
    ASSERT_EQ(impl->completedTextureRuntimeUploads.size(), 2u);

    manager.PumpAsyncLoadsForPaths({first}, 0u);
    manager.PumpAsyncLoadsForPaths({second}, 1u, []
                                   { return true; });
    EXPECT_EQ(impl->completedTextureRuntimeUploads.size(), 2u);
    manager.PumpAsyncLoadsForPaths({second}, 2u);
    EXPECT_TRUE(manager.IsAsyncArtifactLoadPending(first));
    EXPECT_FALSE(manager.IsAsyncArtifactLoadPending(second));
    EXPECT_TRUE(manager.IsResourceRegistered(second));
    EXPECT_EQ(impl->completedTextureRuntimeUploads.size(), 1u);

    manager.PumpAsyncLoadsForPaths({first}, 1u, []
                                   { return true; },
                                   true);
    EXPECT_TRUE(manager.IsResourceRegistered(first));
    EXPECT_TRUE(impl->completedTextureRuntimeUploads.empty());
    manager.UnloadResources();
}

TEST(RenderFrameworkContractTests, MeshRuntimeUploadRhiPumpDefersGpuMeshMaterialization)
{
    using namespace NLS::Render;

    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    ScopedLocatedDriver locatedDriver(driver);
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    ASSERT_NE(impl, nullptr);
    impl->explicitDevice = std::make_shared<ContractDevice>();

    MeshRuntimeUploadRequest request;
    request.vertices.resize(3u);
    request.indices = { 0u, 1u, 2u };
    request.boundingSphere.radius = 1.0f;
    request.debugName = "ContractDeferredMeshRuntimeUpload";

    const uint64_t requestId = DriverResourceAccess::RequestMeshRuntimeUpload(
        driver,
        std::move(request));
    ASSERT_NE(requestId, 0u);

    EXPECT_EQ(Detail::RecordPendingMeshRuntimeUploads(*impl, false), 1u);
    auto completed = DriverResourceAccess::ConsumeMeshRuntimeUploadResult(driver, requestId);
    ASSERT_TRUE(completed.ready);
    ASSERT_TRUE(completed.success) << completed.diagnostic;
    EXPECT_EQ(completed.mesh, nullptr);
    ASSERT_TRUE(completed.uploadRequest.has_value());
    EXPECT_EQ(completed.uploadRequest->vertices.size(), 3u);
    EXPECT_EQ(completed.uploadRequest->indices.size(), 3u);
}

TEST(RenderFrameworkContractTests, MeshRuntimeUploadUsesFrameByteBudgetForMultipleSmallMeshes)
{
    using namespace NLS::Render;

    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    ScopedLocatedDriver locatedDriver(driver);
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    ASSERT_NE(impl, nullptr);
    impl->explicitDevice = std::make_shared<ContractDevice>();

    std::vector<uint64_t> requestIds;
    for (size_t index = 0u; index < 8u; ++index)
    {
        MeshRuntimeUploadRequest request;
        request.vertices.resize(3u);
        request.indices = { 0u, 1u, 2u };
        request.boundingSphere.radius = 1.0f;
        request.debugName = "ContractBatchedMeshRuntimeUpload" + std::to_string(index);
        requestIds.push_back(DriverResourceAccess::RequestMeshRuntimeUpload(
            driver,
            std::move(request)));
        ASSERT_NE(requestIds.back(), 0u);
    }

    EXPECT_EQ(Detail::RecordPendingMeshRuntimeUploads(*impl), requestIds.size());
    for (const auto requestId : requestIds)
    {
        auto completed = DriverResourceAccess::ConsumeMeshRuntimeUploadResult(driver, requestId);
        ASSERT_TRUE(completed.ready);
        ASSERT_TRUE(completed.success) << completed.diagnostic;
        ASSERT_NE(completed.mesh, nullptr);
    }
}

TEST(RenderFrameworkContractTests, CancelledMeshRuntimeUploadDoesNotPublish)
{
    using namespace NLS::Render;

    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    ScopedLocatedDriver locatedDriver(driver);
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    ASSERT_NE(impl, nullptr);
    impl->explicitDevice = std::make_shared<ContractDevice>();

    MeshRuntimeUploadRequest request;
    request.vertices.resize(3u);
    request.indices = { 0u, 1u, 2u };
    request.boundingSphere.radius = 1.0f;
    request.debugName = "ContractCancelledMeshRuntimeUpload";

    const uint64_t requestId = DriverResourceAccess::RequestMeshRuntimeUpload(
        driver,
        std::move(request));
    ASSERT_NE(requestId, 0u);

    DriverResourceAccess::CancelMeshRuntimeUpload(driver, requestId);
    EXPECT_EQ(Detail::RecordPendingMeshRuntimeUploads(*impl), 0u);
    EXPECT_FALSE(DriverResourceAccess::ConsumeMeshRuntimeUploadResult(driver, requestId).ready);
}
#endif

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(RenderFrameworkContractTests, UiRgba8TextureUploadCancelRemovesRecordedUpload)
{
    using namespace NLS::Render;

    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    ASSERT_NE(impl, nullptr);
    impl->explicitDevice = std::make_shared<ContractDevice>();

    const uint64_t requestId = DriverUIAccess::RequestUiRgba8TextureUpload(
        driver,
        {
            1u,
            1u,
            {
                0u, 0u, 255u, 255u,
            },
            "ContractCanceledThumbnailUpload"
        });
    ASSERT_NE(requestId, 0u);

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto uploadContext = std::make_shared<ContractUploadContext>();
    auto completion = std::make_shared<ContractCompletionToken>(RHICompletionStatus{
        RHICompletionStatusCode::Pending,
        "upload pending"
    });
    uploadContext->nextBatchSubmission.accepted = true;
    uploadContext->nextBatchSubmission.acceptedTextureUploads = 1u;
    uploadContext->nextBatchSubmission.completion = completion;

    RHIFrameContext frameContext;
    frameContext.commandBuffer = commandBuffer;
    frameContext.uploadContext = uploadContext;
    frameContext.frameFence = std::make_shared<ContractFence>();

	EXPECT_EQ(Detail::RecordPendingUiRgba8TextureUploads(*impl, frameContext, *commandBuffer), 1u);
    ASSERT_EQ(impl->recordedUiRgba8TextureUploads.size(), 1u);

    DriverUIAccess::CancelUiRgba8TextureUpload(driver, requestId);
    EXPECT_EQ(impl->recordedUiRgba8TextureUploads.size(), 1u)
        << "Cancel must suppress publication but keep accepted upload resources alive until completion.";

    completion->SetStatus({
        RHICompletionStatusCode::Success,
        {}
    });
	EXPECT_EQ(Detail::RecordPendingUiRgba8TextureUploads(*impl, frameContext, *commandBuffer), 0u);
    EXPECT_TRUE(impl->recordedUiRgba8TextureUploads.empty());
    EXPECT_TRUE(impl->completedUiRgba8TextureUploads.empty());
    EXPECT_FALSE(DriverUIAccess::ConsumeUiRgba8TextureUploadResult(driver, requestId).ready);
}

TEST(RenderFrameworkContractTests, UiRgba8TextureUploadCancelDuringSubmitKeepsRecordedUploadUntilCompletion)
{
    using namespace NLS::Render;

    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    ASSERT_NE(impl, nullptr);
    impl->explicitDevice = std::make_shared<ContractDevice>();

    const uint64_t requestId = DriverUIAccess::RequestUiRgba8TextureUpload(
        driver,
        {
            1u,
            1u,
            {
                64u, 128u, 255u, 255u,
            },
            "ContractCancelDuringSubmitThumbnailUpload"
        });
    ASSERT_NE(requestId, 0u);

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto uploadContext = std::make_shared<ContractUploadContext>();
    auto completion = std::make_shared<ContractCompletionToken>(RHICompletionStatus{
        RHICompletionStatusCode::Pending,
        "upload pending"
    });
    uploadContext->nextBatchSubmission.accepted = true;
    uploadContext->nextBatchSubmission.acceptedTextureUploads = 1u;
    uploadContext->nextBatchSubmission.completion = completion;
    uploadContext->onSubmitTexture = [&driver, requestId]()
    {
        DriverUIAccess::CancelUiRgba8TextureUpload(driver, requestId);
    };

    RHIFrameContext frameContext;
    frameContext.commandBuffer = commandBuffer;
    frameContext.uploadContext = uploadContext;
    frameContext.frameFence = std::make_shared<ContractFence>();

	EXPECT_EQ(Detail::RecordPendingUiRgba8TextureUploads(*impl, frameContext, *commandBuffer), 1u);
    EXPECT_EQ(uploadContext->submitBatchCalls, 1u);
    EXPECT_EQ(uploadContext->submitTextureCalls, 0u);
    ASSERT_EQ(impl->recordedUiRgba8TextureUploads.size(), 1u)
        << "Cancel racing with accepted upload submission must not drop the GPU resource keepalive.";
    EXPECT_TRUE(impl->completedUiRgba8TextureUploads.empty());

    completion->SetStatus({
        RHICompletionStatusCode::Success,
        {}
    });
	EXPECT_EQ(Detail::RecordPendingUiRgba8TextureUploads(*impl, frameContext, *commandBuffer), 0u);
    EXPECT_TRUE(impl->recordedUiRgba8TextureUploads.empty());
    EXPECT_TRUE(impl->completedUiRgba8TextureUploads.empty());
}

TEST(RenderFrameworkContractTests, UiRgba8TextureUploadsBecomeRetryableOnDeviceReplacement)
{
    using namespace NLS::Render;

    Driver driver(MakeContractDriverSettings());
    DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto oldDevice = std::make_shared<ContractDevice>();
    DriverTestAccess::SetExplicitDevice(driver, oldDevice);
    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    ASSERT_NE(impl, nullptr);

    constexpr uint64_t kCompletedRequestId = 501u;
    constexpr uint64_t kRecordedRequestId = 502u;
    constexpr uint64_t kPendingRequestId = 503u;
    impl->completedUiRgba8TextureUploads[kCompletedRequestId] = {
        true,
        nullptr,
        nullptr,
        1u,
        1u,
        {}
    };
    impl->recordedUiRgba8TextureUploads.push_back({
        kRecordedRequestId,
        nullptr,
        nullptr,
        nullptr,
        1u,
        1u,
        4u,
        "RecordedThumbnailUpload"
    });
    impl->pendingUiRgba8TextureUploads.push_back({
        kPendingRequestId,
        1u,
        1u,
        { 255u, 0u, 0u, 255u },
        "PendingThumbnailUpload"
    });
    impl->uiRgba8TextureAtlasPages.emplace(
        "thumbnail-atlas",
        DriverImpl::UiRgba8TextureAtlasPage {
            nullptr,
            nullptr,
            2048u,
            oldDevice->GetCacheIdentity()
        });

    auto replacement = std::make_shared<ContractDevice>();
    DriverTestAccess::SetExplicitDevice(driver, replacement);

    ASSERT_TRUE(impl->recordedUiRgba8TextureUploads.empty());
    EXPECT_TRUE(impl->uiRgba8TextureAtlasPages.empty());
    EXPECT_EQ(impl->pendingUiRgba8TextureUploads.size(), 1u)
        << "CPU pixel requests can be replayed after the replacement device is installed.";

    const auto completed = DriverUIAccess::ConsumeUiRgba8TextureUploadResult(
        driver,
        kCompletedRequestId);
    ASSERT_TRUE(completed.ready);
    EXPECT_FALSE(completed.success);
    EXPECT_NE(completed.diagnostic.find("device replacement"), std::string::npos);

    const auto recorded = DriverUIAccess::ConsumeUiRgba8TextureUploadResult(
        driver,
        kRecordedRequestId);
    ASSERT_TRUE(recorded.ready);
    EXPECT_FALSE(recorded.success);
    EXPECT_NE(recorded.diagnostic.find("device replacement"), std::string::npos);
}
#endif

TEST(RenderFrameworkContractTests, ThreadedRhiFrameDoesNotReuseResourcesWhenFenceWaitFails)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);

    auto explicitDevice = std::make_shared<ContractDevice>();
    auto swapchain = std::make_shared<ContractSwapchain>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto commandPool = std::make_shared<ContractCommandPool>();
    auto frameFence = std::make_shared<ContractFence>();
    auto imageAcquiredSemaphore = std::make_shared<ContractSemaphore>();
    auto renderFinishedSemaphore = std::make_shared<ContractSemaphore>();
    frameFence->waitResult = false;
    commandPool->commandBuffer = commandBuffer;

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = commandBuffer;
    frameContext.commandPool = commandPool;
    frameContext.frameFence = frameFence;
    frameContext.imageAcquiredSemaphore = imageAcquiredSemaphore;
    frameContext.renderFinishedSemaphore = renderFinishedSemaphore;

    NLS::Render::RenderFramePacket snapshot;
    snapshot.frameId = 1001u;
    snapshot.targetsSwapchain = true;
    snapshot.renderWidth = 64u;
    snapshot.renderHeight = 64u;

    NLS::Render::RenderScenePackage package;
    package.frameId = snapshot.frameId;
    package.targetsSwapchain = true;
    package.renderWidth = snapshot.renderWidth;
    package.renderHeight = snapshot.renderHeight;

    ASSERT_TRUE(NLS::Render::DriverRendererAccess::TryEnqueueRenderFrame(
        driver,
        snapshot,
        [package](size_t) { return package; }));
    NLS::Render::DriverTestAccess::GetImplForTesting(driver)->frameResourceSlots->RetireSlot(0u, frameFence);

    EXPECT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));

    EXPECT_EQ(frameFence->waitCalls, 1u);
    EXPECT_EQ(frameFence->resetCalls, 0u);
    EXPECT_EQ(imageAcquiredSemaphore->resetCalls, 0u);
    EXPECT_EQ(renderFinishedSemaphore->resetCalls, 0u);
    EXPECT_EQ(commandPool->resetCalls, 0u);
    EXPECT_EQ(commandBuffer->resetCalls, 0u);
    EXPECT_EQ(commandBuffer->beginCalls, 0u);
    EXPECT_EQ(swapchain->acquireCalls, 0u);
    EXPECT_EQ(explicitDevice->GetContractQueue()->submitCalls, 0u);
    EXPECT_EQ(explicitDevice->GetContractQueue()->presentCalls, 0u);
    EXPECT_FALSE(frameContext.hasAcquiredSwapchainImage);
    EXPECT_EQ(frameContext.swapchainBackbufferView, nullptr);

    const auto telemetry = NLS::Render::DriverRendererAccess::GetThreadedFrameTelemetry(driver);
    EXPECT_EQ(telemetry.currentFrameQueueOperationFailureCount, 1u);
    EXPECT_NE(
        telemetry.currentFrameLastQueueOperationFailure.find("BeginThreadedRhiFrame timed out"),
        std::string::npos);
}

TEST(RenderFrameworkContractTests, QueueOperationTelemetrySeparatesCurrentFrameFromCumulativeHistory)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    auto swapchain = std::make_shared<ContractSwapchain>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto frameFence = std::make_shared<ContractFence>();
    auto imageAcquiredSemaphore = std::make_shared<ContractSemaphore>();
    auto renderFinishedSemaphore = std::make_shared<ContractSemaphore>();

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = commandBuffer;
    frameContext.frameFence = frameFence;
    frameContext.imageAcquiredSemaphore = imageAcquiredSemaphore;
    frameContext.renderFinishedSemaphore = renderFinishedSemaphore;

    const auto queue = explicitDevice->GetContractQueue();
    queue->nextSubmitResult = {
        NLS::Render::RHIQueueOperationStatusCode::BackendFailure,
        "first frame submit failed"
    };
    ASSERT_TRUE(PublishContractRenderFrame(driver, false));
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));

    auto failedTelemetry = NLS::Render::DriverRendererAccess::GetThreadedFrameTelemetry(driver);
    EXPECT_EQ(failedTelemetry.queueOperationFailureCount, 1u);
    EXPECT_EQ(failedTelemetry.currentFrameQueueOperationFailureCount, 1u);
    EXPECT_NE(failedTelemetry.currentFrameLastQueueOperationFailure.find("first frame submit failed"), std::string::npos);

    auto& executor = NLS::Render::RhiCommandListExecutor::Get();
    ASSERT_TRUE(executor.HasFailed());
    EXPECT_EQ(executor.GetFailureDiagnostic(), "first frame submit failed");
    EXPECT_EQ(queue->submitCalls, 1u);
    EXPECT_EQ(queue->presentCalls, 0u);
    executor.Initialize(NLS::Render::RhiThreadMode::None, {}, nullptr, &driver);
    ASSERT_FALSE(executor.HasFailed());

    queue->nextSubmitResult = {};
    ASSERT_TRUE(PublishContractRenderFrame(driver, false));
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));

    const auto recoveredTelemetry = NLS::Render::DriverRendererAccess::GetThreadedFrameTelemetry(driver);
    EXPECT_EQ(recoveredTelemetry.queueOperationFailureCount, 1u);
    EXPECT_EQ(recoveredTelemetry.currentFrameQueueOperationFailureCount, 0u);
    EXPECT_TRUE(recoveredTelemetry.currentFrameLastQueueOperationFailure.empty());
    EXPECT_EQ(queue->submitCalls, 2u);
    EXPECT_EQ(queue->presentCalls, 0u);
}

TEST(RenderFrameworkContractTests, DeviceLostQueueOperationIsExposedThroughTelemetry)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    auto swapchain = std::make_shared<ContractSwapchain>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto frameFence = std::make_shared<ContractFence>();
    auto imageAcquiredSemaphore = std::make_shared<ContractSemaphore>();
    auto renderFinishedSemaphore = std::make_shared<ContractSemaphore>();

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = commandBuffer;
    frameContext.frameFence = frameFence;
    frameContext.imageAcquiredSemaphore = imageAcquiredSemaphore;
    frameContext.renderFinishedSemaphore = renderFinishedSemaphore;

    const auto queue = explicitDevice->GetContractQueue();
    queue->nextSubmitResult = {
        NLS::Render::RHIQueueOperationStatusCode::DeviceLost,
        "device removed during submit"
    };

    ASSERT_TRUE(PublishContractRenderFrame(driver, false));
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));

    const auto telemetry = NLS::Render::DriverRendererAccess::GetThreadedFrameTelemetry(driver);
    EXPECT_TRUE(telemetry.deviceLostDetected);
    EXPECT_NE(telemetry.deviceLostReason.find("device removed during submit"), std::string::npos);
}

TEST(RenderFrameworkContractTests, ThreadedTelemetryTryPathStillIncludesDriverFailureDiagnostics)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);

    InjectFrameFailureForTelemetry(driver, 2u, "present failed for telemetry");

    InjectDriverFailureForTelemetry(driver, "driver submit failed for telemetry", false);

    const auto telemetry = NLS::Render::DriverRendererAccess::TryGetThreadedFrameTelemetry(driver);
    ASSERT_TRUE(telemetry.has_value());
    EXPECT_EQ(telemetry->queueOperationFailureCount, 2u);
    EXPECT_NE(telemetry->lastQueueOperationFailure.find("present failed for telemetry"), std::string::npos);
    EXPECT_NE(telemetry->lastQueueOperationFailure.find("driver submit failed for telemetry"), std::string::npos);
    EXPECT_EQ(telemetry->currentFrameQueueOperationFailureCount, 2u);
    EXPECT_NE(
        telemetry->currentFrameLastQueueOperationFailure.find("present failed for telemetry"),
        std::string::npos);
    EXPECT_NE(
        telemetry->currentFrameLastQueueOperationFailure.find("driver submit failed for telemetry"),
        std::string::npos);
}

TEST(RenderFrameworkContractTests, ThreadedTelemetryTryPathReturnsEmptyWhenDriverTelemetrySnapshotIsBusy)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);

    ASSERT_TRUE(NLS::Render::DriverRendererAccess::TryGetThreadedFrameTelemetry(driver).has_value());
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryLockDriverTelemetry(driver));
    EXPECT_FALSE(NLS::Render::DriverRendererAccess::TryGetThreadedFrameTelemetry(driver).has_value());
    NLS::Render::DriverTestAccess::UnlockDriverTelemetry(driver);
    EXPECT_TRUE(NLS::Render::DriverRendererAccess::TryGetThreadedFrameTelemetry(driver).has_value());
}


TEST(RenderFrameworkContractTests, ThreadedTelemetryDiagnosticMergeKeepsSubstringDistinctMessages)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);

    constexpr const char* kDriverSubmitContext =
        "RhiCommandListExecutor::Submit failed: submit";
    constexpr const char* kFrameSubmitContext =
        "RhiCommandListExecutor::Submit failed: submit failed for frame";
    InjectFrameFailureForTelemetry(driver, 1u, kFrameSubmitContext, true);

    InjectDriverFailureForTelemetry(driver, kDriverSubmitContext, true);

    const auto telemetry = NLS::Render::DriverRendererAccess::TryGetThreadedFrameTelemetry(driver);
    ASSERT_TRUE(telemetry.has_value());
    EXPECT_EQ(telemetry->queueOperationFailureCount, 1u);
    EXPECT_NE(telemetry->lastQueueOperationFailure.find(kFrameSubmitContext), std::string::npos);
    EXPECT_NE(
        telemetry->lastQueueOperationFailure.find(std::string(" | driver: ") + kDriverSubmitContext),
        std::string::npos);
    EXPECT_EQ(telemetry->currentFrameQueueOperationFailureCount, 1u);
    EXPECT_NE(
        telemetry->currentFrameLastQueueOperationFailure.find(kFrameSubmitContext),
        std::string::npos);
    EXPECT_NE(
        telemetry->currentFrameLastQueueOperationFailure.find(std::string(" | driver: ") + kDriverSubmitContext),
        std::string::npos);
    EXPECT_TRUE(telemetry->deviceLostDetected);
    EXPECT_NE(telemetry->deviceLostReason.find(kFrameSubmitContext), std::string::npos);
    EXPECT_NE(
        telemetry->deviceLostReason.find(std::string(" | driver: ") + kDriverSubmitContext),
        std::string::npos);
}

TEST(RenderFrameworkContractTests, ThreadedTelemetryDiagnosticMergeTreatsDelimiterInsideRawMessageAsData)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);

    constexpr const char* kDriverSubmitContext =
        "RhiCommandListExecutor::Submit failed: submit";
    const std::string frameRawMessage =
        std::string("frame raw text containing delimiter | driver: ") + kDriverSubmitContext;
    InjectFrameFailureForTelemetry(driver, 2u, frameRawMessage);

    InjectDriverFailureForTelemetry(driver, kDriverSubmitContext, true);

    const auto telemetry = NLS::Render::DriverRendererAccess::TryGetThreadedFrameTelemetry(driver);
    ASSERT_TRUE(telemetry.has_value());
    const std::string expectedMergedMessage =
        frameRawMessage + std::string(" | driver: ") + kDriverSubmitContext;
    EXPECT_EQ(telemetry->queueOperationFailureCount, 2u);
    EXPECT_EQ(telemetry->lastQueueOperationFailure, expectedMergedMessage);
    EXPECT_EQ(telemetry->currentFrameQueueOperationFailureCount, 2u);
    EXPECT_EQ(telemetry->currentFrameLastQueueOperationFailure, expectedMergedMessage);
}

TEST(RenderFrameworkContractTests, DX12TextureDoesNotExposeRawVoidNativeTextureHandle)
{
    static_assert(!HasRawNativeTextureHandle<NLS::Render::NativeDX12Texture>);
    static_assert(HasTaggedNativeImageHandle<NLS::Render::NativeDX12Texture>);
    SUCCEED();
}

TEST(RenderFrameworkContractTests, CompletionTokenExposesExplicitPollContract)
{
    class PollCountingToken final : public NLS::Render::RHICompletionToken
    {
    public:
        std::string_view GetDebugName() const override { return "PollCountingToken"; }

        NLS::Render::RHICompletionStatus Poll() override
        {
            ++pollCalls;
            return {
                pollCalls > 1u
                    ? NLS::Render::RHICompletionStatusCode::Success
                    : NLS::Render::RHICompletionStatusCode::Pending,
                {}
            };
        }

        NLS::Render::RHICompletionStatus Wait(uint64_t = 0) override
        {
            return Poll();
        }

        size_t pollCalls = 0u;
    };

    PollCountingToken token;

    const auto firstStatus = token.GetStatus();
    EXPECT_EQ(firstStatus.code, NLS::Render::RHICompletionStatusCode::Pending);
    EXPECT_EQ(token.pollCalls, 1u);

    EXPECT_TRUE(token.IsComplete());
    EXPECT_EQ(token.pollCalls, 2u);
}

TEST(RenderFrameworkContractTests, ScenePreviewReadbackUsesOnlySubmittedGeometryAndPreservesOverflow)
{
    using namespace NLS::Render;
    RenderFramePacket packet;
    auto preview = std::make_shared<PostSubmitTextureReadbackState>();
    preview->sceneDrawStats.emplace();
    auto ordinary = std::make_shared<PostSubmitTextureReadbackState>();
    packet.postSubmitTextureReadbacks.emplace_back().state = preview;
    packet.postSubmitTextureReadbacks.emplace_back().state = ordinary;
    packet.postSubmitTextureReadbacks.emplace_back().state.reset();
    DrawCallOptimizationStats visibility;
    visibility.rawVisibleObjectCount = 5u;
    visibility.submittedSceneDrawCount = 5u;
    visibility.objectDataOverflowDroppedObjectCount = 1u;
    NLS::Engine::PublishSceneReadbackStats(packet, visibility, 3u);
    ASSERT_TRUE(preview->sceneDrawStats);
    EXPECT_EQ(preview->sceneDrawStats->rawVisibleObjectCount, 5u);
    EXPECT_EQ(preview->sceneDrawStats->submittedSceneDrawCount, 3u);
    EXPECT_EQ(preview->sceneDrawStats->objectDataOverflowDroppedObjectCount, 1u);
    EXPECT_FALSE(ordinary->sceneDrawStats);
}

TEST(RenderFrameworkContractTests, ScenePreviewRoutesShadedAssetsAndIsolatesMeshOverlays)
{
    using namespace NLS::Engine;
    EXPECT_EQ(ResolveSceneRendererKind(ScenePreviewKind::Prefab, SceneRendererKind::Deferred), SceneRendererKind::Deferred);
    EXPECT_EQ(ResolveSceneRendererKind(ScenePreviewKind::Material, SceneRendererKind::Forward), SceneRendererKind::Forward);
    EXPECT_EQ(ResolveSceneRendererKind(ScenePreviewKind::Mesh, SceneRendererKind::Deferred), SceneRendererKind::Forward);
    Scene scene;
    const auto preview = CreatePreviewSceneDescriptor(scene, ScenePreviewKind::Prefab);
    EXPECT_TRUE(preview.suppressHZBOcclusion);
    EXPECT_TRUE(preview.suppressLightGridCompute);
    EXPECT_FALSE(preview.includeSkyboxes);
    EXPECT_FALSE(preview.viewOptions.includeParticles);
    EXPECT_FALSE(preview.viewOptions.postProcessing);
    EXPECT_EQ(preview.viewOptions.backgroundColor.w, 0.0f);
    const BaseSceneRenderer::SceneDescriptor normal{scene, std::nullopt, nullptr};
    EXPECT_TRUE(normal.includeSkyboxes);
    EXPECT_TRUE(normal.viewOptions.includeParticles);
    EXPECT_TRUE(normal.viewOptions.postProcessing);
}

TEST(RenderFrameworkContractTests, ScenePreviewEffectUsesOnlyDeclaredViewsAndFreezesTheSubmittedConfiguration)
{
    using namespace NLS::Engine;
    Scene scene;
    const auto resolve = [](ScenePreviewKind view, SceneRendererKind path = SceneRendererKind::Deferred)
    {
        return ResolveScenePreviewEffects(view, path);
    };
    const auto original = resolve(ScenePreviewKind::Material);
    const auto prefab = resolve(ScenePreviewKind::Prefab);
    const auto forward = resolve(ScenePreviewKind::Material, SceneRendererKind::Forward);
    ScenePreviewEffect effect;
    effect.views = {ScenePreviewKind::Material};
    effect.renderer = SceneRendererKind::Deferred;
    effect.configuration = "wire";
    effect.configure = [](SceneRenderOptions& options)
    { options.geometryMode = SceneGeometryDrawMode::Wireframe; };
    {
        ScenePreviewEffectRegistration registration("Test.Wire", effect);
        const auto active = resolve(ScenePreviewKind::Material);
        EXPECT_NE(original->fingerprint, active->fingerprint);
        EXPECT_EQ(prefab->fingerprint, resolve(ScenePreviewKind::Prefab)->fingerprint);
        EXPECT_EQ(forward->fingerprint, resolve(ScenePreviewKind::Material, SceneRendererKind::Forward)->fingerprint);
        registration.Update(effect);
        EXPECT_EQ(active->fingerprint, resolve(ScenePreviewKind::Material)->fingerprint);

        effect.configuration = "shaded-wire";
        effect.configure = [](SceneRenderOptions& options)
        { options.geometryMode = SceneGeometryDrawMode::ShadedWireframe; };
        registration.Update(effect);
        const auto changed = resolve(ScenePreviewKind::Material);
        EXPECT_NE(active->fingerprint, changed->fingerprint);
        EXPECT_EQ(CreatePreviewSceneDescriptor(scene, ScenePreviewKind::Material, active).viewOptions.geometryMode, SceneGeometryDrawMode::Wireframe);
        EXPECT_EQ(CreatePreviewSceneDescriptor(scene, ScenePreviewKind::Material).viewOptions.geometryMode, SceneGeometryDrawMode::ShadedWireframe);
        EXPECT_EQ(CreatePreviewSceneDescriptor(scene, ScenePreviewKind::Prefab).viewOptions.geometryMode, SceneGeometryDrawMode::Shaded);

        ++effect.version;
        registration.Update(effect);
        EXPECT_NE(changed->fingerprint, resolve(ScenePreviewKind::Material)->fingerprint);
        effect.enabled = false;
        registration.Update(effect);
        EXPECT_EQ(original->fingerprint, resolve(ScenePreviewKind::Material)->fingerprint);
        EXPECT_EQ(CreatePreviewSceneDescriptor(scene, ScenePreviewKind::Material).viewOptions.geometryMode, SceneGeometryDrawMode::Shaded);
        effect.enabled = true;
        registration.Update(effect);
    }
    EXPECT_EQ(original->fingerprint, resolve(ScenePreviewKind::Material)->fingerprint);
}

TEST(RenderFrameworkContractTests, DeferredBackgroundPreviewAbortsPrewarmAndChecksPipelineReadiness)
{
    using namespace NLS::Engine;
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    ScopedLocatedDriver located(driver);
    Scene scene;
    DeferredSceneRenderer::ConstructionOptions options;
    options.loadPipelineResources = false;
    DeferredSceneRenderer renderer(driver, options);
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frame;
    frame.renderWidth = frame.renderHeight = 64u;
    frame.camera = &camera;
    ASSERT_TRUE(NLS::Render::ABaseRenderer::TryBeginGlobalFrameForBackgroundPreview());
    struct FrameGuard
    {
        ~FrameGuard() { NLS::Render::ABaseRenderer::EndGlobalFrameForBackgroundPreview(); }
    } guard;
    renderer.AddDescriptor<BaseSceneRenderer::SceneDescriptor>(CreatePreviewSceneDescriptor(scene, ScenePreviewKind::Prefab));
    const auto warmup = renderer.PrewarmBackgroundPreviewDraws(frame, 17u, 4u);
    EXPECT_TRUE(warmup.supported);
    EXPECT_TRUE(warmup.complete);
    EXPECT_EQ(warmup.nextDrawIndex, 0u);
    EXPECT_FALSE(renderer.IsFrameActive());
    renderer.AddDescriptor<BaseSceneRenderer::SceneDescriptor>(CreatePreviewSceneDescriptor(scene, ScenePreviewKind::Prefab));
    renderer.BeginFrameForBackgroundPreview(frame);
    ASSERT_TRUE(renderer.IsFrameActive());
    EXPECT_TRUE(renderer.IsThreadedFramePublishSkippedForCurrentFrame());
    EXPECT_FALSE(renderer.GetFrameDescriptor().applyToneMapping);
    renderer.AbortFrameForBackgroundPreview();
}

TEST(RenderFrameworkContractTests, BackgroundPreviewPrewarmReusesOnlyUnchangedLivePrefabGeometry)
{
    using namespace NLS::Engine;
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    ScopedLocatedDriver located(driver);
    Scene scene;
    NLS::Render::Camera camera;
    NLS::Render::FrameDescriptor frame;
    frame.renderWidth = frame.renderHeight = 64u;
    frame.camera = &camera;
    ASSERT_TRUE(NLS::Render::ABaseRenderer::TryBeginGlobalFrameForBackgroundPreview());
    struct FrameGuard
    {
        ~FrameGuard() { NLS::Render::ABaseRenderer::EndGlobalFrameForBackgroundPreview(); }
    } guard;
    DeferredSceneRenderer::ConstructionOptions options;
    options.loadPipelineResources = false;
    for (const auto kind : {SceneRendererKind::Forward, SceneRendererKind::Deferred})
    {
        auto renderer = CreateSceneRenderer(driver, kind, options);
        BaseSceneRenderer::BackgroundPreviewDrawCache cache;
        const auto batch = [&](ScenePreviewKind preview = ScenePreviewKind::Prefab)
        {
            renderer->AddDescriptor<BaseSceneRenderer::SceneDescriptor>(CreatePreviewSceneDescriptor(scene, preview));
            const auto result = renderer->PrewarmBackgroundPreviewDraws(frame, 0u, 1u, std::chrono::microseconds(0), &cache);
            EXPECT_TRUE(result.complete);
            EXPECT_FALSE(renderer->IsFrameActive());
            return cache;
        };

        auto previous = batch();
        ASSERT_TRUE(previous);
        {
            NLS::Render::Material unrelated;
        }
        EXPECT_EQ(previous, batch());
        scene.MarkRenderContentChanged();
        EXPECT_NE(previous, batch());
        previous = cache;
        camera.SetVisibleLayerMask(camera.GetVisibleLayerMask() ^ 1u);
        EXPECT_NE(previous, batch());
        previous = cache;
        frame.renderWidth += 16u;
        EXPECT_NE(previous, batch());
        previous = cache;
        camera.SetFov(camera.GetFov() + 5.0f);
        camera.CacheMatrices(frame.renderWidth, frame.renderHeight);
        EXPECT_NE(previous, batch());
        previous.reset();
        std::weak_ptr<BaseSceneRenderer::BackgroundPreviewDrawList> borrowed = cache;
        EXPECT_FALSE(batch(ScenePreviewKind::Material));
        EXPECT_TRUE(borrowed.expired());
    }
}

TEST(RenderFrameworkContractTests, DefaultSceneRendererFactoryCreatesDeferredRenderer)
{
    EXPECT_EQ(
        NLS::Engine::GetDefaultSceneRendererKind(),
        NLS::Engine::SceneRendererKind::Deferred);

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    NLS::Render::Driver driver(settings);
    ScopedLocatedDriver locatedDriver(driver);

    NLS::Engine::DeferredSceneRenderer::ConstructionOptions options;
    options.loadPipelineResources = false;
    const auto renderer = NLS::Engine::CreateSceneRenderer(
        driver,
        NLS::Engine::GetDefaultSceneRendererKind(),
        options);
    ASSERT_NE(renderer, nullptr);
    EXPECT_NE(dynamic_cast<NLS::Engine::DeferredSceneRenderer*>(renderer.get()), nullptr);
}

TEST(RenderFrameworkContractTests, DriverLightGridSettingDefaultsEnabledAndCanBeDisabled)
{
    NLS::Render::DriverSettings defaultSettings;
    defaultSettings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    NLS::Render::Driver defaultDriver(defaultSettings);

    EXPECT_TRUE(NLS::Render::DriverRendererAccess::IsLightGridEnabled(defaultDriver));

    NLS::Render::DriverSettings disabledSettings;
    disabledSettings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    disabledSettings.enableLightGrid = false;
    NLS::Render::Driver disabledDriver(disabledSettings);

    EXPECT_FALSE(NLS::Render::DriverRendererAccess::IsLightGridEnabled(disabledDriver));
}

TEST(RenderFrameworkContractTests, ThreadedDrainResultIsActionableForCallers)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);

    EXPECT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));
    EXPECT_TRUE(NLS::Render::DriverRendererAccess::TryDrainThreadedRendering(driver));
}

TEST(RenderFrameworkContractTests, RenderCommandPresentWaitsForSubmittedFrame)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    auto swapchain = std::make_shared<ContractSwapchain>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto commandPool = std::make_shared<ContractCommandPool>();
    auto frameFence = std::make_shared<ContractFence>();
    auto imageAcquiredSemaphore = std::make_shared<ContractSemaphore>();
    auto renderFinishedSemaphore = std::make_shared<ContractSemaphore>();
    commandPool->commandBuffer = commandBuffer;

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = commandBuffer;
    frameContext.commandPool = commandPool;
    frameContext.frameFence = frameFence;
    frameContext.imageAcquiredSemaphore = imageAcquiredSemaphore;
    frameContext.renderFinishedSemaphore = renderFinishedSemaphore;

    auto boundary = NLS::Render::DriverUIAccess::BuildUICompositionSyncBoundary(driver);
    EXPECT_FALSE(boundary.sceneToUiWaitSemaphore.IsValid());
    EXPECT_FALSE(boundary.uiToPresentSignalSemaphore.IsValid());

    ASSERT_TRUE(PublishContractRenderFrame(driver, true));
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));

    const auto queue = explicitDevice->GetContractQueue();
    ASSERT_EQ(queue->submitCalls, 1u);
    ASSERT_EQ(queue->presentCalls, 1u);
    ASSERT_EQ(queue->lastPresentDesc.waitSemaphores.size(), 1u);
    EXPECT_EQ(queue->lastPresentDesc.waitSemaphores.front(), renderFinishedSemaphore);
    EXPECT_FALSE(queue->lastPresentDesc.uiSignalSemaphore.IsValid());
    EXPECT_EQ(queue->lastPresentDesc.signalFence, frameFence);

    boundary = NLS::Render::DriverUIAccess::BuildUICompositionSyncBoundary(driver);
    EXPECT_FALSE(boundary.sceneToUiWaitSemaphore.IsValid());
    EXPECT_FALSE(boundary.uiToPresentSignalSemaphore.IsValid());
    EXPECT_EQ(boundary.uiToPresentSignalValue, 0u);
}

TEST(RenderFrameworkContractTests, UiCompositionSceneWaitIsOneShotAfterSubmittedOffscreenFrame)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    auto swapchain = std::make_shared<ContractSwapchain>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto commandPool = std::make_shared<ContractCommandPool>();
    auto frameFence = std::make_shared<ContractFence>();
    auto renderFinishedSemaphore = std::make_shared<ContractSemaphore>();
    commandPool->commandBuffer = commandBuffer;

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = commandBuffer;
    frameContext.commandPool = commandPool;
    frameContext.frameFence = frameFence;
    frameContext.renderFinishedSemaphore = renderFinishedSemaphore;

    ASSERT_TRUE(PublishContractRenderFrame(driver, false));
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));

    auto boundary = NLS::Render::DriverUIAccess::BuildUICompositionSyncBoundary(driver);
    ASSERT_TRUE(boundary.sceneToUiWaitSemaphore.IsValid());
    EXPECT_EQ(boundary.sceneToUiWaitSemaphore.handle, renderFinishedSemaphore.get());
    EXPECT_EQ(boundary.sceneToUiWaitSemaphore.value, 1u);

    boundary = NLS::Render::DriverUIAccess::BuildUICompositionSyncBoundary(driver);
    EXPECT_FALSE(boundary.sceneToUiWaitSemaphore.IsValid());
}

TEST(RenderFrameworkContractTests, UiCompositionSceneWaitSurvivesBeginningDifferentFrameSlot)
{
    auto settings = MakeContractDriverSettings();
    settings.framesInFlight = 2u;

    NLS::Render::Driver driver(settings);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    auto swapchain = std::make_shared<ContractSwapchain>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    auto commandBuffer0 = std::make_shared<ContractCommandBuffer>();
    auto commandPool0 = std::make_shared<ContractCommandPool>();
    auto frameFence0 = std::make_shared<ContractFence>();
    auto renderFinishedSemaphore0 = std::make_shared<ContractSemaphore>();
    commandPool0->commandBuffer = commandBuffer0;

    auto& frameContext0 = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext0.commandBuffer = commandBuffer0;
    frameContext0.commandPool = commandPool0;
    frameContext0.frameFence = frameFence0;
    frameContext0.renderFinishedSemaphore = renderFinishedSemaphore0;

    auto commandBuffer1 = std::make_shared<ContractCommandBuffer>();
    auto commandPool1 = std::make_shared<ContractCommandPool>();
    auto frameFence1 = std::make_shared<ContractFence>();
    auto renderFinishedSemaphore1 = std::make_shared<ContractSemaphore>();
    commandPool1->commandBuffer = commandBuffer1;

    auto& frameContext1 = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 1u);
    frameContext1.commandBuffer = commandBuffer1;
    frameContext1.commandPool = commandPool1;
    frameContext1.frameFence = frameFence1;
    frameContext1.renderFinishedSemaphore = renderFinishedSemaphore1;

    ASSERT_TRUE(PublishContractRenderFrame(driver, false));
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));

    bool checkedBoundary = false;
    commandPool1->onReset = [&]
    {
        const auto boundary = NLS::Render::DriverUIAccess::BuildUICompositionSyncBoundary(driver);
        EXPECT_TRUE(boundary.sceneToUiWaitSemaphore.IsValid());
        EXPECT_EQ(boundary.sceneToUiWaitSemaphore.handle, renderFinishedSemaphore0.get());
        EXPECT_EQ(boundary.sceneToUiWaitSemaphore.value, 1u);
        checkedBoundary = true;
    };
    ASSERT_EQ(NLS::Render::DriverRendererAccess::ReserveReusableFrameContextSlotIndex(driver), 1u);
    ASSERT_TRUE(PublishContractRenderFrame(driver, false));
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));
    EXPECT_TRUE(checkedBoundary);
}

TEST(RenderFrameworkContractTests, UiCompositionSceneWaitClearsWhenReusableFrameSlotBeginsAfterFenceWait)
{
    auto settings = MakeContractDriverSettings();
    settings.framesInFlight = 1u;

    NLS::Render::Driver driver(settings);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    auto swapchain = std::make_shared<ContractSwapchain>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    auto commandPool = std::make_shared<ContractCommandPool>();
    auto frameFence = std::make_shared<ContractFence>();
    auto renderFinishedSemaphore = std::make_shared<ContractSemaphore>();
    commandPool->commandBuffer = commandBuffer;

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.commandBuffer = commandBuffer;
    frameContext.commandPool = commandPool;
    frameContext.frameFence = frameFence;
    frameContext.renderFinishedSemaphore = renderFinishedSemaphore;

    ASSERT_TRUE(PublishContractRenderFrame(driver, false));
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));

    ASSERT_EQ(explicitDevice->GetContractQueue()->lastSubmitDesc.signalSemaphores.size(), 1u);
    EXPECT_EQ(explicitDevice->GetContractQueue()->lastSubmitDesc.signalSemaphores.front(), renderFinishedSemaphore);
    EXPECT_EQ(renderFinishedSemaphore->waitValue, 1u);

    bool checkedBoundary = false;
    commandPool->onReset = [&]
    {
        const auto boundary = NLS::Render::DriverUIAccess::BuildUICompositionSyncBoundary(driver);
        EXPECT_FALSE(boundary.sceneToUiWaitSemaphore.IsValid());
        checkedBoundary = true;
    };
    ASSERT_TRUE(PublishContractRenderFrame(driver, false));
    ASSERT_TRUE(NLS::Render::DriverTestAccess::TryDrainThreadedRendering(driver));
    EXPECT_TRUE(checkedBoundary);
}

TEST(RenderFrameworkContractTests, UiCompositionBoundaryIgnoresUnsubmittedRenderFinishedSemaphore)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    auto swapchain = std::make_shared<ContractSwapchain>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);
    NLS::Render::DriverTestAccess::SetExplicitSwapchain(driver, swapchain);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.renderFinishedSemaphore = std::make_shared<ContractSemaphore>();

    const auto boundary = NLS::Render::DriverUIAccess::BuildUICompositionSyncBoundary(driver);
    EXPECT_FALSE(boundary.sceneToUiWaitSemaphore.IsValid());
}

TEST(RenderFrameworkContractTests, FrameGraphResourceLifetimeContractKeepsTransientResourcesUntilRetiredFrame)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 9u;
    frameContext.commandBuffer = commandBuffer;
    frameContext.resourceStateTracker = NLS::Render::CreateDefaultResourceStateTracker();
    frameContext.resourceStateTracker->BeginFrame(frameContext.frameIndex);

    NLS::Render::FrameGraphExecutionContext executionContext{
        driver,
        explicitDevice.get(),
        commandBuffer.get(),
        &frameContext
    };

    NLS::Render::FrameGraphTexture texture;
    NLS::Render::FrameGraphTexture::Desc textureDesc;
    textureDesc.extent = { 64u, 64u, 1u };
    textureDesc.format = NLS::Render::TextureFormat::RGBA8;
    textureDesc.usage =
        NLS::Render::TextureUsageFlags::ColorAttachment |
        NLS::Render::TextureUsageFlags::Sampled;
    textureDesc.debugName = "ContractTransientColor";

    NLS::Render::FrameGraphBuffer buffer;
    NLS::Render::FrameGraphBuffer::Desc bufferDesc;
    bufferDesc.size = 256u;
    bufferDesc.type = NLS::Render::BufferType::ShaderStorage;
    bufferDesc.usage = NLS::Render::BufferUsage::DynamicDraw;
    bufferDesc.debugName = "ContractTransientLightList";

    texture.create(textureDesc, &executionContext);
    buffer.create(bufferDesc, &executionContext);

    std::weak_ptr<NLS::Render::RHITexture> weakTexture = texture.explicitTexture;
    std::weak_ptr<NLS::Render::RHITextureView> weakTextureView = texture.explicitView;
    std::weak_ptr<NLS::Render::RHIBuffer> weakBuffer = buffer.explicitBuffer;

    auto stats = frameContext.resourceStateTracker->GetStats();
    EXPECT_EQ(stats.transientTextureRegistrations, 1u);
    EXPECT_EQ(stats.transientTextureViewRegistrations, 1u);
    EXPECT_EQ(stats.transientBufferRegistrations, 1u);

    texture.destroy(textureDesc, &executionContext);
    buffer.destroy(bufferDesc, &executionContext);
    EXPECT_EQ(texture.explicitTexture, nullptr);
    EXPECT_EQ(texture.explicitView, nullptr);
    EXPECT_EQ(buffer.explicitBuffer, nullptr);
    EXPECT_FALSE(weakTexture.expired());
    EXPECT_FALSE(weakTextureView.expired());
    EXPECT_FALSE(weakBuffer.expired());

    frameContext.resourceStateTracker->RetireTransientResources(frameContext.frameIndex - 1u);
    EXPECT_FALSE(weakTexture.expired());
    EXPECT_FALSE(weakTextureView.expired());
    EXPECT_FALSE(weakBuffer.expired());

    frameContext.resourceStateTracker->RetireTransientResources(frameContext.frameIndex);
    stats = frameContext.resourceStateTracker->GetStats();
    EXPECT_EQ(stats.retiredTransientTextures, 1u);
    EXPECT_EQ(stats.retiredTransientTextureViews, 1u);
    EXPECT_EQ(stats.retiredTransientBuffers, 1u);
    EXPECT_TRUE(weakTexture.expired());
    EXPECT_TRUE(weakTextureView.expired());
    EXPECT_TRUE(weakBuffer.expired());
}

TEST(RenderFrameworkContractTests, FrameGraphUniformBufferUsesGenericReadStateForExplicitTracking)
{
    NLS::Render::Driver driver(MakeContractDriverSettings());
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
    auto explicitDevice = std::make_shared<ContractDevice>();
    auto commandBuffer = std::make_shared<ContractCommandBuffer>();
    NLS::Render::DriverTestAccess::SetExplicitDevice(driver, explicitDevice);

    auto& frameContext = NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
    frameContext.frameIndex = 11u;
    frameContext.commandBuffer = commandBuffer;
    frameContext.resourceStateTracker = NLS::Render::CreateDefaultResourceStateTracker();
    frameContext.resourceStateTracker->BeginFrame(frameContext.frameIndex);

    NLS::Render::FrameGraphExecutionContext executionContext{
        driver,
        explicitDevice.get(),
        commandBuffer.get(),
        &frameContext
    };

    NLS::Render::FrameGraphBuffer buffer;
    NLS::Render::FrameGraphBuffer::Desc desc;
    desc.size = 256u;
    desc.type = NLS::Render::BufferType::Uniform;
    desc.usage = NLS::Render::BufferUsage::DynamicDraw;
    desc.debugName = "ContractTransientUniform";
    buffer.create(desc, &executionContext);

    ASSERT_NE(buffer.explicitBuffer, nullptr);
    EXPECT_EQ(buffer.explicitBuffer->GetDesc().memoryUsage, NLS::Render::MemoryUsage::CPUToGPU);

    buffer.preRead(desc, 0u, &executionContext);
    EXPECT_EQ(commandBuffer->barrierCalls, 0u);

    commandBuffer->lastBarrierDesc = {};
    buffer.preWrite(desc, 0u, &executionContext);
    EXPECT_EQ(commandBuffer->barrierCalls, 0u);
}

TEST(RenderFrameworkContractTests, UE427RhiCommandListSubmissionMetadataTracksLifecycleAndChildOrder)
{
    NLS::Render::RHICommandListSubmissionMetadata emptyList;
    emptyList.debugName = "EmptyImmediate";
    emptyList.queueType = NLS::Render::QueueType::Graphics;
    emptyList.lifecycleState = NLS::Render::RHICommandListLifecycleState::Closed;

    EXPECT_TRUE(emptyList.IsSubmittable());
    EXPECT_FALSE(emptyList.HasVisibleWork());
    EXPECT_EQ(emptyList.commandCount, 0u);
    EXPECT_EQ(emptyList.visibleDrawCount, 0u);

    NLS::Render::RHICommandListSubmissionMetadata basePass;
    basePass.debugName = "BasePass";
    basePass.queueType = NLS::Render::QueueType::Graphics;
    basePass.lifecycleState = NLS::Render::RHICommandListLifecycleState::Recording;
    basePass.RecordCommand(NLS::Render::RHICommandListCommandKind::DrawIndexed, 2u);

    EXPECT_FALSE(basePass.IsSubmittable());
    EXPECT_TRUE(basePass.HasVisibleWork());
    EXPECT_EQ(basePass.commandCount, 1u);
    EXPECT_EQ(basePass.visibleDrawCount, 2u);

    basePass.Close();
    EXPECT_EQ(basePass.lifecycleState, NLS::Render::RHICommandListLifecycleState::Closed);
    EXPECT_TRUE(basePass.IsSubmittable());

    NLS::Render::RHICommandListSubmissionMetadata lightGrid;
    lightGrid.debugName = "LightGrid";
    lightGrid.queueType = NLS::Render::QueueType::Compute;
    lightGrid.lifecycleState = NLS::Render::RHICommandListLifecycleState::Closed;
    lightGrid.RecordCommand(NLS::Render::RHICommandListCommandKind::Dispatch, 0u);

    NLS::Render::RHICommandListSubmissionMetadata immediate;
    immediate.debugName = "Immediate";
    immediate.queueType = NLS::Render::QueueType::Graphics;
    immediate.lifecycleState = NLS::Render::RHICommandListLifecycleState::Recording;
    immediate.QueueChildSubmission(lightGrid);
    immediate.QueueChildSubmission(basePass);
    immediate.Close();

    ASSERT_EQ(immediate.childSubmissions.size(), 2u);
    EXPECT_EQ(immediate.childSubmissions[0].debugName, "LightGrid");
    EXPECT_EQ(immediate.childSubmissions[0].queueType, NLS::Render::QueueType::Compute);
    EXPECT_EQ(immediate.childSubmissions[0].submitOrder, 0u);
    EXPECT_EQ(immediate.childSubmissions[1].debugName, "BasePass");
    EXPECT_EQ(immediate.childSubmissions[1].queueType, NLS::Render::QueueType::Graphics);
    EXPECT_EQ(immediate.childSubmissions[1].submitOrder, 1u);
    EXPECT_EQ(immediate.commandCount, 2u);
    EXPECT_EQ(immediate.visibleDrawCount, 2u);
    EXPECT_TRUE(immediate.HasVisibleWork());
}
