#pragma once

#include "Rendering/RHI/Core/RHICommand.h"
#include <optional>

namespace NLS::Render
{
    class ResourceStateTracker;
    class DescriptorAllocator;
    class UploadContext;

    struct NLS_RENDER_API RHISubmitDesc
    {
        std::vector<std::shared_ptr<class RHICommandBuffer>> commandBuffers;
        std::vector<std::shared_ptr<class RHISemaphore>> waitSemaphores;
        std::vector<std::shared_ptr<class RHISemaphore>> signalSemaphores;
        std::shared_ptr<class RHIFence> signalFence;
    };

    struct NLS_RENDER_API RHIPresentDesc
    {
        std::shared_ptr<class RHISwapchain> swapchain;
        uint32_t imageIndex = 0;
        std::vector<std::shared_ptr<class RHISemaphore>> waitSemaphores;
        // CPU-side frame-resource retirement fence. Backends should signal it after
        // queue-side present waits/calls are ordered, but it is not a compositor
        // ownership fence for swapchain backbuffer destruction.
        std::shared_ptr<class RHIFence> signalFence;
        // Optional UI rendering signal semaphore retained for compatibility with non-migrated tests.
        // Backend should wait on this semaphore before presenting to ensure UI rendering completes first
        NativeHandle uiSignalSemaphore;
        uint64_t uiSignalValue = 0u;
        std::optional<bool> vsyncOverride;
    };

    enum class RHIQueueOperationStatusCode : uint8_t
    {
        Success,
        InvalidArgument,
        BackendFailure,
        DeviceLost,
        /**
         * The queue accepted (or may have accepted) the present request, but the
         * surface no longer matches the swapchain - Vulkan reports this as
         * VK_ERROR_OUT_OF_DATE_KHR. It is a routine race against a window resize,
         * not a device failure: the submission stays valid and the swapchain has to
         * be rebuilt at its current size before the next present.
         */
        SwapchainOutOfDate
    };

    struct NLS_RENDER_API RHIQueueOperationResult
    {
        RHIQueueOperationStatusCode code = RHIQueueOperationStatusCode::Success;
        std::string message;
        // True when any GPU-visible queue work may have been accepted, even if the
        // operation later failed before all requested signals were queued.
        bool mayHaveQueuedGpuWork = false;
        // True only when signalFence was successfully queued and can be used as
        // the CPU retire point for frame-scoped resources.
        bool frameFenceSignalQueued = false;

        bool Succeeded() const { return code == RHIQueueOperationStatusCode::Success; }

        /**
         * True when the operation itself did not fail but the swapchain must be
         * rebuilt before the next present.
         */
        bool RequiresSwapchainRecreation() const
        {
            return code == RHIQueueOperationStatusCode::SwapchainOutOfDate;
        }
    };

    struct NLS_RENDER_API RHIAcquiredImage
    {
        uint32_t imageIndex = 0;
        std::shared_ptr<class RHITextureView> imageView;
        bool suboptimal = false;
    };

    class NLS_RENDER_API RHISwapchain : public RHIObject
    {
    public:
        virtual const SwapchainDesc& GetDesc() const = 0;
        virtual uint32_t GetImageCount() const = 0;
        virtual std::optional<RHIAcquiredImage> AcquireNextImage(
            const std::shared_ptr<RHISemaphore>& signalSemaphore,
            const std::shared_ptr<RHIFence>& signalFence) = 0;
        virtual std::shared_ptr<RHITextureView> GetBackbufferView(uint32_t index) { return nullptr; } // Returns view for swapchain backbuffer
        virtual bool Resize(uint32_t width, uint32_t height) = 0;

        // Take exclusive ownership of the display mode, or give it back.
        //
        // A borderless fullscreen window is arranged by the window layer alone and never reaches
        // here. This is the other thing: the swapchain resizes the display target to the requested
        // mode and then asks the driver for exclusive ownership, which is why the refresh rate
        // travels with the call rather than through Resize.
        //
        // Returns false when the request could not be honoured, so a caller can degrade to the
        // borderless form instead of reporting a mode change that did not happen. The default
        // refuses: a backend with no notion of owning the display must not look like it has one.
        virtual bool SetExclusiveFullscreen(bool enabled, uint32_t /*refreshRateHz*/) { return !enabled; }
        virtual NativeHandle GetNativeSwapchainHandle() { return {}; } // For backend-specific access
    };

    class NLS_RENDER_API RHIQueue : public RHIObject
    {
    public:
        virtual QueueType GetType() const = 0;
        virtual void Submit(const RHISubmitDesc& submitDesc) = 0;
        virtual void Present(const RHIPresentDesc& presentDesc) = 0;
        virtual RHIQueueOperationResult SubmitChecked(const RHISubmitDesc& submitDesc)
        {
            (void)submitDesc;
            return {
                RHIQueueOperationStatusCode::BackendFailure,
                "RHI queue does not implement status-returning SubmitChecked"
            };
        }
        virtual RHIQueueOperationResult PresentChecked(const RHIPresentDesc& presentDesc)
        {
            (void)presentDesc;
            return {
                RHIQueueOperationStatusCode::BackendFailure,
                "RHI queue does not implement status-returning PresentChecked"
            };
        }
    };

    struct NLS_RENDER_API RHIFrameContext
    {
        uint64_t frameIndex = 0;
        uint32_t swapchainImageIndex = 0;
        bool hasAcquiredSwapchainImage = false;
        std::shared_ptr<RHICommandPool> commandPool;
        std::shared_ptr<RHICommandBuffer> commandBuffer;
        std::shared_ptr<RHIFence> frameFence;
        std::shared_ptr<RHISemaphore> imageAcquiredSemaphore;
        std::shared_ptr<RHISemaphore> renderFinishedSemaphore;
        std::shared_ptr<RHISemaphore> computeFinishedSemaphore;
        std::shared_ptr<ResourceStateTracker> resourceStateTracker;
        std::shared_ptr<DescriptorAllocator> descriptorAllocator;
        std::shared_ptr<UploadContext> uploadContext;
        std::vector<std::shared_ptr<RHICommandPool>> parallelCommandPools;
        std::vector<std::shared_ptr<RHICommandBuffer>> parallelCommandBuffers;
        std::vector<std::shared_ptr<RHICommandPool>> childCommandPools;
        std::vector<std::shared_ptr<RHICommandBuffer>> childCommandBuffers;
        size_t uploadBytesReserved = 0;
        std::shared_ptr<RHITextureView> swapchainBackbufferView; // View for swapchain backbuffer, used when outputBuffer is nullptr
        // UI overlay colour target used when the snapshot needs a post-UI effect pass.
        std::shared_ptr<RHITextureView> uiOverlayOffscreenView;
        std::shared_ptr<RHITexture> swapchainDepthStencilTexture;
        std::shared_ptr<RHITextureView> swapchainDepthStencilView;
        std::shared_ptr<RHITexture> sceneColorTexture;
        std::shared_ptr<RHITextureView> sceneColorView;
        std::shared_ptr<RHITexture> sceneDepthStencilTexture;
        std::shared_ptr<RHITextureView> sceneDepthStencilView;
        std::shared_ptr<RHIBindingSet> sceneOutputBindingSet;
        std::shared_ptr<RHITexture> explicitReadbackTexture;
        uint64_t explicitReadbackTextureGeneration = 0u;
        // Auxiliary direct lists use the same frame-slot GPU retirement gate as
        // the main and parallel lists. Slot 0 is extraction, 1 + work-unit index
        // is its optional graphics queue release.
        struct AuxiliaryCommandResources
        {
            std::shared_ptr<RHICommandPool> pool;
            std::shared_ptr<RHICommandBuffer> buffer;
        };
        static constexpr size_t MaxRetainedCommandResourceSlots = 32u;
        std::vector<AuxiliaryCommandResources> auxiliaryCommandResources;
    };
}
