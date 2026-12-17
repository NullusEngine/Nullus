#pragma once

#include "Rendering/Context/AsyncMeshRuntimeUpload.h"
#include "Rendering/Context/AsyncTextureRuntimeUpload.h"

#include <cstddef>
#include <cstdint>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Rendering/Context/FrameDebugCapture.h"
#include "Rendering/Context/FrameSubmissionTelemetry.h"
#include "Rendering/FrameGraph/TransientResourcePool.h"
#include "Rendering/RHI/Core/RHIEnums.h"
#include "Rendering/RHI/Utils/DescriptorAllocator/DescriptorAllocator.h"
#include "UI/Rendering/UiDrawDataSnapshot.h"
#include "RenderDef.h"

namespace NLS::Maths
{
    class Vector4;
}

namespace NLS::Render
{
struct RHIUiCommandStreamSnapshot;
    enum class FramePublishState : uint8_t;
    struct PipelineState;
}

namespace NLS::Render
{
    struct FrameGraphExecutionContext;
    struct TransientResourcePoolStats;
}

namespace NLS::Render
{
    enum class EGraphicsBackend : uint8_t;
    enum class EComparaisonAlgorithm : uint8_t;
    enum class EPixelDataFormat : uint8_t;
    enum class EPixelDataType : uint8_t;
    enum class EPrimitiveMode : uint8_t;
    enum class ERasterizationMode : uint8_t;
    struct EngineDiagnosticsSettings;
}

namespace NLS::Render
{
    class IMesh;
    class Material;
    struct MaterialPipelineStateOverrides;
}

namespace NLS::Render
{
    enum class BufferType : uint8_t;
    enum class BufferUsage : uint8_t;
    class RHIBuffer;
    class RHICommandBuffer;
    class RHIBindingLayout;
    class RHIBindingSet;
    class DescriptorAllocator;
    class RHIDevice;
    class PipelineCache;
    class RHITexture;
    class RHIFence;
    class RHITextureView;
    class RHISwapchain;
    enum class TextureDimension : uint8_t;
    struct RHIReadbackResult;
    struct NativeRenderDeviceInfo;
    struct FramebufferDesc;
    struct RHIBufferDesc;
    struct RHIBindingLayoutDesc;
    struct RHIBindingSetDesc;
    struct RHIFrameContext;
    struct RHITextureViewDesc;
}

namespace NLS::Render
{
    class Driver;
    class DriverImpl;
    struct RenderFramePacket;
    struct RenderScenePackage;
    struct ThreadedFrameTelemetry;

    NLS_RENDER_API Driver* TryGetLocatedDriver();
    NLS_RENDER_API Driver& RequireLocatedDriver(std::string_view ownerName = {});
    NLS_RENDER_API std::optional<EGraphicsBackend> TryGetLocatedActiveGraphicsBackend();
    NLS_RENDER_API void MarkLocatedDriverUnsafeGpuWorkQuarantined(const std::string& reason);
    NLS_RENDER_API void MarkLocatedDriverDeviceLost(const std::string& reason);

    // Binds frame resources to this execution context, including migrating workers.
    class NLS_RENDER_API ScopedFrameResourceContext final
    {
    public:
        ScopedFrameResourceContext(const Driver& driver, size_t slotIndex);
        ~ScopedFrameResourceContext();
        ScopedFrameResourceContext(const ScopedFrameResourceContext&) = delete;
        ScopedFrameResourceContext& operator=(const ScopedFrameResourceContext&) = delete;

        static std::optional<size_t> GetSlotIndex(const DriverImpl& driver);

    private:
        static const ScopedFrameResourceContext*& Current();
        const DriverImpl* m_driver;
        size_t m_slotIndex;
        const ScopedFrameResourceContext* m_previous;
    };

    struct NLS_RENDER_API DriverRendererAccess final
    {
        static bool SetPreviewVsyncOverride(Driver& driver,std::optional<bool> value);
        static std::optional<bool> GetEffectivePresentVsync(const Driver& driver);
        static bool HasExplicitRHI(const Driver& driver);
        static bool IsThreadedRenderingEnabled(const Driver& driver);
        static bool IsLightGridEnabled(const Driver& driver);
        static std::shared_ptr<RHIDevice> GetExplicitDevice(const Driver& driver);
        /// @brief Captures the active window's swapchain before building a threaded scene.
        /// @param driver Graphics driver owning the frame.
        /// @return Captured presentation target or null for a headless driver.
        static std::shared_ptr<RHISwapchain> CaptureSwapchain(const Driver& driver);
        static void PrepareSwapchainSceneOutput(Driver& driver, RenderScenePackage& package);
        static bool TryEnqueueRenderFrame(
            Driver& driver,
            const RenderFramePacket& packet,
            RenderSceneBuildCommand renderSceneBuilder,
            size_t* publishedSlotIndex = nullptr,
            uint64_t* publishedFrameId = nullptr,
            bool backgroundPreview = false);
        static void CancelBackgroundPreviewPublicationRequest(Driver& driver);
        static bool TryDrainThreadedRendering(
            Driver& driver,
            bool applyPendingSwapchainResize = true,
            std::optional<std::chrono::milliseconds> timeout = std::nullopt);

        struct FrameLatencyDebugStats
        {
            uint32_t openFrameCount = 0u;
            uint64_t openedFrameCount = 0u;
            uint64_t retiredFrameCount = 0u;
            uint64_t stalledFrameCount = 0u;
            uint64_t stallTimeoutCount = 0u;
            uint64_t totalStallTimeNanoseconds = 0u;
        };

        static FrameLatencyDebugStats GetFrameLatencyDebugStats(const Driver& driver);
        static bool TryWaitForSubmittedGpuWork(Driver& driver);
        static void DrainThreadedRendering(Driver& driver);
        static ThreadedFrameTelemetry GetThreadedFrameTelemetry(const Driver& driver);
        static std::optional<ThreadedFrameTelemetry> TryGetThreadedFrameTelemetry(const Driver& driver);
        static void ResetThreadedReservedSlotWaitMeasurementWindowMaxNs(Driver& driver);
        static uint64_t GetThreadedReservedSlotWaitMeasurementWindowMaxNs(const Driver& driver);
        static std::vector<uint64_t> CollectStreamingDependencyPins(const Driver& driver);

        static void SetViewport(
            Driver& driver,
            uint32_t x,
            uint32_t y,
            uint32_t width,
            uint32_t height);
        static PipelineState CreatePipelineState(const Driver& driver);
        static bool SupportsEditorPickingReadback(const Driver& driver);
        static FrameGraphExecutionContext CreateFrameGraphExecutionContext(const Driver& driver);
        static std::optional<size_t> GetActiveFrameContextSlotIndex(const Driver& driver);
        static size_t GetFrameContextSlotCount(const Driver& driver);

        /**
         * Fence that proves the active frame slot's GPU work finished.
         *
         * Pooled transients must be handed back with this fence so they cannot be
         * reissued while the GPU still reads them. Returns null when no frame
         * context is active; callers must then create/destroy directly instead of
         * pooling, because there is no proof point.
         */
        static std::shared_ptr<RHIFence> GetActiveFrameRetirementFence(const Driver& driver);

        /**
         * Acquires a pooled transient texture for the active frame.
         *
         * Returns null when the pool is unavailable, so callers keep their
         * direct-create fallback. The caller owns the returned texture and must
         * hand it back through ReleaseTransientTexture.
         */
        static std::shared_ptr<RHITexture> AcquireTransientTexture(
            const Driver& driver,
            const RHITextureDesc& desc);

        /**
         * Returns a transient texture to the pool, bound to the active frame's
         * retirement fence. Falls back to dropping the pointer (immediate
         * release) when no fence exists.
         */
        static void ReleaseTransientTexture(
            const Driver& driver,
            const std::shared_ptr<RHITexture>& texture);
        static size_t GetFrameResourceSlotCount(const Driver& driver);
        static std::optional<size_t> ReserveReusableFrameContextSlotIndex(Driver& driver);
        static std::optional<size_t> ReserveReusableFrameContextSlotIndexForPreparedPublication(
            Driver& driver,
            bool waitForRetirement = true,
            bool targetsSwapchain = false);
        static std::optional<size_t> ReserveReusableFrameContextSlotIndexForPreparedPublication(
            Driver& driver,
            std::chrono::steady_clock::time_point retirementDeadline,
            bool waitForRetirement = true,
            bool targetsSwapchain = false);
        static bool ReleaseReservedFrameContextSlotIndex(Driver& driver, size_t slotIndex);
        static std::optional<size_t> GetReservedFrameContextSlotIndex(const Driver& driver);
        static std::shared_ptr<RHICommandBuffer> GetActiveExplicitCommandBuffer(const Driver& driver);
        static std::shared_ptr<RHITextureView> GetSwapchainBackbufferView(const Driver& driver);
        static std::shared_ptr<RHITextureView> GetSwapchainDepthStencilView(const Driver& driver);
        static std::shared_ptr<RHITexture> ResolveReadbackTexture(const Driver& driver);
        static bool HasCompletedReadbackTexture(
            const Driver& driver,
            const std::shared_ptr<RHITexture>& texture);
        static bool HasCompletedReadbackTexture(
            const Driver& driver,
            const std::shared_ptr<RHITexture>& texture,
            uint64_t generation);
        static uint64_t BeginReadbackTextureSubmission(
            const Driver& driver,
            const std::shared_ptr<RHITexture>& texture);
        static bool SetActiveReadbackTexture(
            const Driver& driver,
            const std::shared_ptr<RHITexture>& texture,
            uint64_t generation = 0u);
        static void InvalidateCompletedReadbackTexture(
            const Driver& driver,
            const std::shared_ptr<RHITexture>& texture);
        static std::shared_ptr<PipelineCache> GetPipelineCache(const Driver& driver);
        static std::shared_ptr<DescriptorAllocator> GetActiveDescriptorAllocator(const Driver& driver);

        static std::shared_ptr<RHIBindingLayout> CreateExplicitBindingLayout(
            const Driver& driver,
            const RHIBindingLayoutDesc& desc);

        static std::shared_ptr<RHIBindingSet> CreateExplicitBindingSet(
            const Driver& driver,
            const RHIBindingSetDesc& desc,
            DescriptorAllocationLifetime allocationLifetime =
                DescriptorAllocationLifetime::TransientFrame);

        static void ReadPixels(
            const Driver& driver,
            uint32_t x,
            uint32_t y,
            uint32_t width,
            uint32_t height,
            EPixelDataFormat format,
            EPixelDataType type,
            void* data);
        static void ReadPixels(
            const Driver& driver,
            const std::shared_ptr<RHITexture>& texture,
            uint32_t x,
            uint32_t y,
            uint32_t width,
            uint32_t height,
            EPixelDataFormat format,
            EPixelDataType type,
            void* data);
        static RHIReadbackResult ReadPixelsChecked(
            const Driver& driver,
            uint32_t x,
            uint32_t y,
            uint32_t width,
            uint32_t height,
            EPixelDataFormat format,
            EPixelDataType type,
            void* data);
        static RHIReadbackResult ReadPixelsChecked(
            const Driver& driver,
            const std::shared_ptr<RHITexture>& texture,
            uint32_t x,
            uint32_t y,
            uint32_t width,
            uint32_t height,
            EPixelDataFormat format,
            EPixelDataType type,
            void* data);
        static RHIReadbackResult BeginReadPixels(
            const Driver& driver,
            uint32_t x,
            uint32_t y,
            uint32_t width,
            uint32_t height,
            EPixelDataFormat format,
            EPixelDataType type,
            void* data);
        static RHIReadbackResult BeginReadPixels(
            const Driver& driver,
            const std::shared_ptr<RHITexture>& texture,
            uint32_t x,
            uint32_t y,
            uint32_t width,
            uint32_t height,
            EPixelDataFormat format,
            EPixelDataType type,
            void* data);
        static RHIReadbackResult PollReadbackCompletion(
            const Driver& driver,
            const RHIReadbackResult& readback);

        static void Clear(
            Driver& driver,
            bool colorBuffer,
            bool depthBuffer,
            bool stencilBuffer,
            const Maths::Vector4& color);
        static const EngineDiagnosticsSettings& GetDiagnosticsSettings(const Driver& driver);
        static void SetDiagnosticsSettings(Driver& driver, const EngineDiagnosticsSettings& settings);
    };

    struct NLS_RENDER_API DriverUIAccess final
    {
        struct Rgba8TextureUploadRequest
        {
            uint32_t width = 0u;
            uint32_t height = 0u;
            std::vector<uint8_t> rgbaPixels;
            // Preserve the original aggregate-initializer order for
            // standalone uploads; atlas fields are optional extensions.
            std::string debugName;
            TextureColorSpace colorSpace = TextureColorSpace::Linear;
            // The historical request name is retained for source compatibility.
            // Non-RGBA8 reduced artifacts use their native format and pitches;
            // atlas uploads remain RGBA8-only.
            TextureFormat format = TextureFormat::RGBA8;
            uint32_t rowPitch = 0u;
            uint32_t slicePitch = 0u;
            // Non-empty page keys route the upload into an existing atlas page
            // owned by the render thread. Empty keys retain standalone behavior.
            std::string atlasPageKey;
            uint32_t atlasPageSize = 0u;
            uint32_t atlasX = 0u;
            uint32_t atlasY = 0u;
            std::shared_ptr<class RHITexture> targetTexture;
            std::shared_ptr<class RHITextureView> targetTextureView;
            uint32_t targetX = 0u;
            uint32_t targetY = 0u;
        };

        struct Rgba8TextureUploadResult
        {
            bool ready = false;
            bool success = false;
            std::shared_ptr<RHITexture> texture;
            std::shared_ptr<RHITextureView> textureView;
            uint32_t width = 0u;
            uint32_t height = 0u;
            std::string diagnostic;
        };

        struct UICompositionSyncBoundary
        {
            NativeHandle sceneToUiWaitSemaphore;
            NativeHandle uiToPresentSignalSemaphore;
            uint64_t uiToPresentSignalValue = 0u;
        };

        static NativeRenderDeviceInfo GetNativeDeviceInfo(const Driver& driver);
        static void MarkUnsafeGpuWorkQuarantined(Driver& driver, const std::string& reason);
        static void MarkDeviceLost(Driver& driver, const std::string& reason);
        static void ReleaseUITextureHandles(Driver& driver);
        static void PresentSwapchain(Driver& driver);
        static uint64_t GetSuccessfulPresentationCount(const Driver& driver);
        static void SetPolygonMode(Driver& driver, ERasterizationMode mode);
        static bool IsRenderDocAvailable(const Driver& driver);
        static bool ShouldForceRenderDocCaptureFrameRender(const Driver& driver);
        static bool QueueRenderDocCapture(Driver& driver, const std::string& label = {});
        static bool QueueRenderDocCaptureForNextExternalOutput(Driver& driver, const std::string& label = {});
        static bool StartRenderDocCapture(Driver& driver);
        static bool EndRenderDocCapture(Driver& driver);
        static bool OpenLatestRenderDocCapture(const Driver& driver);
        static std::string GetRenderDocCaptureDirectory(const Driver& driver);
        static bool GetRenderDocAutoOpenEnabled(const Driver& driver);
        static void SetRenderDocAutoOpenEnabled(Driver& driver, bool enabled);
        static void SetRenderDocEnabled(Driver& driver, bool enabled);
        static bool IsRenderDocEnabled(const Driver& driver);
        static void PublishUiRenderCommands(
            Driver& driver,
            std::shared_ptr<const RHIUiCommandStreamSnapshot> commands);

        static std::shared_ptr<const RHIUiCommandStreamSnapshot> ConsumePendingUiRenderCommands(
            Driver& driver);

        static void PublishUiDrawDataSnapshot(
            Driver& driver,
            std::shared_ptr<const NLS::UI::UiDrawDataSnapshot> snapshot);
        static bool PublishUiOnlyFrame(
            Driver& driver,
            uint32_t renderWidth,
            uint32_t renderHeight,
            size_t* publishedSlotIndex = nullptr,
            uint64_t* publishedFrameId = nullptr,
            // False leaves pending UI data untouched when no slot is immediately reusable.
            bool waitForRetirement = true);
        /**
         * @brief Takes the pending overlay only if it belongs to the destination window.
         * @param driver Owner of the pending snapshot.
         * @param consumedGeneration Optional token for restoring an unconsumed snapshot.
         * @param observedPresentationInvalidationGeneration Optional presentation revision.
         * @param destination Optional target package that receives the sampled texture identities.
         * @return The captured overlay, or null if no matching snapshot is pending.
         */
        static std::shared_ptr<const NLS::UI::UiDrawDataSnapshot> ConsumePendingUiDrawDataSnapshot(
            Driver& driver,
            uint64_t* consumedGeneration = nullptr,
            uint64_t* observedPresentationInvalidationGeneration = nullptr,
            RenderScenePackage* destination = nullptr);
        static bool RestoreConsumedUiDrawDataSnapshotIfUnchanged(
            Driver& driver,
            std::shared_ptr<const NLS::UI::UiDrawDataSnapshot> snapshot,
            uint64_t consumedGeneration);
        static NLS::UI::UiTextureId RegisterUiTextureView(
            Driver& driver,
            const std::shared_ptr<RHITextureView>& textureView,
            NLS::UI::UiTextureSynchronizationScope synchronizationScope);
        /**
         * @brief Replays the selected event prefix against isolated render targets.
         * @param driver Driver that owns the captured resources.
         * @param stream Commands ordered by the submitted event sequence.
         * @param targetEventIndex Inclusive event limit.
         * @param error Diagnostic when replay cannot produce an attachment.
         * @param attachment Color slot, -1 for depth or -2 for stencil.
         * @return Completed target for display or readback, or null on failure.
         */
        static std::shared_ptr<RHITexture> ReplayFrameDebugToEvent(
            Driver& driver,
            const std::vector<FrameReplayCommand>& stream,
            size_t targetEventIndex,
            std::string& error,
            int32_t attachment = 0);
        static void ReleaseUiTextureView(
            Driver& driver,
            const std::shared_ptr<RHITextureView>& textureView);
        // Invalid or unregistered views are ignored because they cannot affect UI presentation.
        static void NotifyUiTextureContentChanged(
            Driver& driver,
            const std::shared_ptr<RHITextureView>& textureView);
        static void NotifyUiTextureContentChanged(
            Driver& driver,
            const std::vector<uint64_t>& textureIdentities);
        static void RecordUiOverlayPresentationSucceeded(
            Driver& driver,
            const std::shared_ptr<const NLS::UI::UiDrawDataSnapshot>& snapshot,
            uint64_t observedPresentationInvalidationGeneration);
        static uint64_t RequestUiRgba8TextureUpload(
            Driver& driver,
            Rgba8TextureUploadRequest request);
        static bool SupportsUiRgba8TextureAtlasRegionUploads(const Driver& driver);
        static Rgba8TextureUploadResult ConsumeUiRgba8TextureUploadResult(
            Driver& driver,
            uint64_t requestId);
        static void CancelUiRgba8TextureUpload(
            Driver& driver,
            uint64_t requestId);
        static void NotifyUiOverlayFontAtlasChanged(Driver& driver);
        static void NotifyUiOverlaySwapchainWillResize(Driver& driver);

        // UI synchronization - get the semaphore UI should wait on before rendering
        static NativeHandle GetRenderFinishedSemaphore(Driver& driver);
        static UICompositionSyncBoundary BuildUICompositionSyncBoundary(Driver& driver);
        static void SetUICompositionSignal(Driver& driver, NativeHandle semaphore, uint64_t value);
        // UI synchronization - set the semaphore UI signals after rendering (Present waits on this)
        static void SetUISignalSemaphore(Driver& driver, NativeHandle semaphore, uint64_t value);
    };

    struct NLS_RENDER_API DriverResourceAccess final
    {
        struct MeshRuntimeUploadDiagnostics
        {
            size_t pendingRequestCount = 0u;
            size_t completedResultCount = 0u;
            uint64_t requestedCount = 0u;
            uint64_t recordTickCount = 0u;
            uint64_t rhiIdleTickCount = 0u;
            uint64_t recordedCount = 0u;
            uint64_t consumedCount = 0u;
            uint64_t failedCount = 0u;
            uint64_t canceledCount = 0u;
            uint64_t driverInstanceIdentity = 0u;
            uint64_t lastRequestedRequestId = 0u;
            uint64_t lastSwappedBatchCount = 0u;
            uint64_t emptyRecordTickCount = 0u;
            uint64_t lastRecordedRequestId = 0u;
            uint64_t lastConsumedRequestId = 0u;
            uint64_t lastCanceledRequestId = 0u;
        };

        static uint64_t RequestMeshRuntimeUpload(
            Driver& driver,
            MeshRuntimeUploadRequest request);
        static MeshRuntimeUploadResult ConsumeMeshRuntimeUploadResult(
            Driver& driver,
            uint64_t requestId);
        static void CancelMeshRuntimeUpload(
            Driver& driver,
            uint64_t requestId);
        static MeshRuntimeUploadDiagnostics GetMeshRuntimeUploadDiagnostics(
            const Driver& driver);

        struct TextureRuntimeUploadDiagnostics
        {
            size_t pendingRequestCount = 0u;
            size_t completedResultCount = 0u;
            uint64_t requestedCount = 0u;
            uint64_t recordedCount = 0u;
            uint64_t consumedCount = 0u;
            uint64_t failedCount = 0u;
            uint64_t canceledCount = 0u;
            size_t pendingStagingBytes = 0u;
        };

        static uint64_t RequestTextureRuntimeUpload(
            Driver& driver,
            TextureRuntimeUploadRequest request);
        static TextureRuntimeUploadResult ConsumeTextureRuntimeUploadResult(
            Driver& driver,
            uint64_t requestId);
        static void CancelTextureRuntimeUpload(
            Driver& driver,
            uint64_t requestId);
        static TextureRuntimeUploadDiagnostics GetTextureRuntimeUploadDiagnostics(
            const Driver& driver);

        struct TransientPoolDiagnostics
        {
            TransientResourcePoolStats stats{};
            bool quarantined = false;
            std::string quarantineDiagnostic;
        };

        /** Pool telemetry for editor panels; empty stats when no pool exists. */
        static TransientPoolDiagnostics GetTransientPoolDiagnostics(const Driver& driver);
    };

#if defined(NLS_ENABLE_TEST_HOOKS)
    struct NLS_RENDER_API DriverTestAccess final
    {
        static void SetExplicitDevice(Driver& driver, std::shared_ptr<RHIDevice> explicitDevice);
        static void RebuildExplicitFrameContexts(Driver& driver, size_t frameContextCount);
        static void SetExplicitSwapchain(Driver& driver, std::shared_ptr<RHISwapchain> explicitSwapchain);
        static RHIFrameContext& EnsureFrameContext(Driver& driver, size_t index);
        static void SetFrameContextDescriptorAllocator(
            Driver& driver,
            size_t index,
            std::shared_ptr<DescriptorAllocator> descriptorAllocator);
        static const RHIFrameContext* PeekFrameContext(const Driver& driver, size_t index);
        static void SetCompletedReadbackTexture(
            Driver& driver,
            std::shared_ptr<RHITexture> texture);
        static void SetCompletedReadbackTexture(
            Driver& driver,
            std::shared_ptr<RHITexture> texture,
            uint64_t generation);
        static size_t GetRetainedThreadedSubmitResourceCount(const Driver& driver);
#if defined(NLS_ENABLE_TEST_HOOKS)
        static DriverImpl* GetImplForTesting(Driver& driver);
        static void ShutdownRhiResourcesForTesting(Driver& driver);
        static size_t GetPendingMeshRuntimeUploadCount(const Driver& driver);
#endif
        static void AgePendingSwapchainResize(
            Driver& driver,
            std::chrono::steady_clock::duration age);
        static bool TryLockThreadedRhiSubmission(Driver& driver);
        static void UnlockThreadedRhiSubmission(Driver& driver);
        static void LockThreadedRhiSubmission(Driver& driver);
        static bool TryLockDriverTelemetry(Driver& driver);
        static void UnlockDriverTelemetry(Driver& driver);
        static bool TryLockFrameTelemetry(Driver& driver);
        static void UnlockFrameTelemetry(Driver& driver);
        static void SetRenderSceneObserver(
            Driver& driver,
            std::function<void(const RenderFramePacket&, const RenderScenePackage&)> observer);
        static void SetRhiFrameObserver(
            Driver& driver,
            std::function<void(const RhiSubmissionFrame&)> observer);
        static void PauseThreadedRenderingWorkers(Driver& driver);
        static bool TryDrainThreadedRendering(Driver& driver, bool applyPendingSwapchainResize = true);
        static void DrainThreadedRendering(Driver& driver);
    };
#endif
}
