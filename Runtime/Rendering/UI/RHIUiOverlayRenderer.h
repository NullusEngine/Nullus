#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "RenderDef.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/UI/RHIUiFontAtlas.h"
#include "Rendering/UI/RHIUiTextureRegistry.h"
#include "UI/Rendering/UiDrawDataSnapshot.h"
#include "UI/Rendering/UIRenderCommandList.h"
#include "UI/Rendering/UIRenderDevice.h"
#include "UI/Rendering/UIShaderInfoAllocator.h"
#include "UI/Rendering/UIRenderClipTexture.h"
#include "UI/Rendering/UIRenderCommandAdapter.h"

namespace NLS::Render
{
    class RHICommandBuffer;
    class RHIBuffer;
    class RHIBindingLayout;
    class RHIDevice;
    class RHIGraphicsPipeline;
    class RHIPipelineLayout;
    class RHIShaderModule;
    class RHITextureView;
    struct RHIRenderTargetLayoutDesc;
}

namespace NLS::Render
{
    using NLS::UI::UiDrawDataSnapshot;
    using NLS::UI::UiTextureId;
    using NLS::UI::UiTextureSynchronizationScope;
    using NLS::UI::UiDrawDataCopyDiagnostics;
    using NLS::UI::UiDrawVertex;
    struct NLS_RENDER_API RHIUiOverlayDynamicBufferTelemetry
    {
        uint32_t allocationCount = 0u;
        uint32_t reallocationCount = 0u;
        uint64_t contentCacheHitCount = 0u;
        uint64_t contentCacheMissCount = 0u;
        uint64_t uploadedVertexBytes = 0u;
        uint64_t uploadedIndexBytes = 0u;
        uint64_t totalCpuCopyTimeNanoseconds = 0u;
    };

    struct NLS_RENDER_API RHIUiOverlayRecordingResult
    {
        bool success = false;
        bool recordedDraws = false;
        RHIUiOverlayDynamicBufferTelemetry dynamicBufferTelemetry;
        std::string message;
    };

    struct NLS_RENDER_API RHIUiCommandFrameParams
    {
        uint64_t frameId = 0u;
        uint32_t viewportWidth = 0u;
        uint32_t viewportHeight = 0u;
        float dpiScale = 1.0f;
        // A resizing child surface can keep its previous buffer aspect ratio. Zero uses the uniform DPI scale.
        float framebufferScaleY = 0.0f;
        NLS::UI::UIRenderCommandAdaptOptions adaptOptions{};
    };

    struct NLS_RENDER_API RHIUiCommandStreamSnapshot
    {
        NLS::UI::UIRenderCommandList commands;
        NLS::UI::UIRenderDevice device;
        NLS::UI::UIShaderInfoAllocator shaderInfos;
        NLS::UI::UIRenderClipTexture clipTexture;
        std::vector<NLS::UI::UIDrawTextRun> textRuns;
        std::vector<NLS::UI::UIDrawMaskLayer> maskLayers;
        std::vector<NLS::UI::UIDrawMaskStack> maskStacks;
        RHIUiCommandFrameParams params;
        uint64_t contentSignature = 0u;
        // Shared only by streams with identical geometry, layout, masks and texture adaptation.
        // The presentation signature above omits physical page offsets and cannot replace this key.
        std::shared_ptr<std::atomic<uint64_t>> preparedDrawSignature;
    };

    struct NLS_RENDER_API RHIUiOverlayPreparedResourceSnapshot
    {
        std::shared_ptr<RHIBuffer> vertexBuffer;
        std::shared_ptr<RHIBuffer> indexBuffer;
        std::vector<std::shared_ptr<RHITextureView>> fontAtlasTextureViews;
        std::vector<std::shared_ptr<RHITextureView>> fontAtlasUploadedTextureViews;
        std::vector<std::shared_ptr<RHITextureView>> registeredTextureViews;
    };

    enum class RHIUiCommandFilter
    {
        All,
        BaseOnly,
        EffectsOnly
    };

    class NLS_RENDER_API RHIUiOverlayRenderer
    {
    public:
        explicit RHIUiOverlayRenderer(RHIUiTextureRegistry* textureRegistry = nullptr);

        RHIUiOverlayRecordingResult PrepareFrameResources(
            RHIDevice& device,
            RHICommandBuffer& commandBuffer,
            const UiDrawDataSnapshot& snapshot,
            size_t frameResourceSlot,
            const RHIRenderTargetLayoutDesc& renderTargetLayout);
        // Direct command-stream entry point. The renderer owns the CPU-to-GPU flattening; callers hand it the retained
        // command list and device pages instead of a pre-adapted snapshot.
        bool EnsureClipTexture(RHIDevice& device, RHICommandBuffer& commandBuffer,
            const RHIUiCommandStreamSnapshot& stream, std::string& errorMessage);

        /**
         * @brief Converts an immutable command stream while swapchain acquisition is in flight.
         * @param stream Source retained until the matching preparation or slot reuse.
         * @param frameResourceSlot Frame slot reserved for this submission.
         */
        void StageCommandStream(const std::shared_ptr<const RHIUiCommandStreamSnapshot>& stream, size_t frameResourceSlot);
        RHIUiOverlayRecordingResult PrepareCommandStreamResources(
            RHIDevice& device,
            RHICommandBuffer& commandBuffer,
            const RHIUiCommandStreamSnapshot& stream,
            size_t frameResourceSlot,
            const RHIRenderTargetLayoutDesc& renderTargetLayout);

        RHIUiOverlayRecordingResult RecordCommandStream(
            RHICommandBuffer& commandBuffer,
            const RHIUiCommandStreamSnapshot& stream,
            size_t frameResourceSlot,
            RHIUiCommandFilter filter = RHIUiCommandFilter::All);

        RHIUiOverlayRecordingResult RenderCommandStream(
            RHIDevice& device,
            RHICommandBuffer& commandBuffer,
            const NLS::UI::UIRenderCommandList& commands,
            const NLS::UI::UIRenderDevice& uiDevice,
            const std::vector<NLS::UI::UIDrawTextRun>& textRuns,
            const RHIUiCommandFrameParams& params,
            size_t frameResourceSlot,
            const RHIRenderTargetLayoutDesc& renderTargetLayout);

        RHIUiOverlayRecordingResult RecordPrepared(
            RHICommandBuffer& commandBuffer,
            const UiDrawDataSnapshot& snapshot,
            size_t frameResourceSlot,
            RHIUiCommandFilter filter = RHIUiCommandFilter::All);
        // Offscreen colour target used when the snapshot needs a post-UI effect pass.
        // The renderer owns the target so the overlay pass can render into it without
        // swapping the swapchain texture underneath the frame graph.
        std::shared_ptr<RHITextureView> EnsureOffscreenColorTarget(
            RHIDevice& device,
            uint32_t width,
            uint32_t height,
            TextureFormat format,
            TextureColorSpace colorSpace);
        void ReleaseOffscreenColorTarget();
        [[nodiscard]] std::shared_ptr<RHITextureView> GetOffscreenColorView() const;
        std::shared_ptr<RHITextureView> EnsureOffscreenEffectLayerTarget(
            RHIDevice& device,
            uint32_t width,
            uint32_t height,
            TextureFormat format,
            TextureColorSpace colorSpace);
        [[nodiscard]] std::shared_ptr<RHITextureView> GetOffscreenEffectLayerView() const;
        // Draws a fullscreen quad sampling the offscreen overlay target into the
        // currently bound render pass. The executor calls this for a UIEffect pass.
        RHIUiOverlayRecordingResult RecordOffscreenEffect(
            RHIDevice& device,
            RHICommandBuffer& commandBuffer,
            const std::shared_ptr<RHITextureView>& sourceView,
            const std::shared_ptr<RHITextureView>& effectLayerView,
            size_t frameResourceSlot,
            const RHIRenderTargetLayoutDesc& renderTargetLayout,
            const NLS::UI::UIRenderEffect& effect,
            uint32_t width,
            uint32_t height);
        [[nodiscard]] NLS::UI::UIRenderEffect GetLastEffect() const;
        [[nodiscard]] RHIUiOverlayPreparedResourceSnapshot GetPreparedResourceSnapshot(
            const UiDrawDataSnapshot& snapshot,
            size_t frameResourceSlot) const;

#if defined(NLS_ENABLE_TEST_HOOKS)
        [[nodiscard]] RHIUiFontAtlas& FontAtlas() { return m_fontAtlas; }
#endif
        [[nodiscard]] RHIUiTextureRegistry* TextureRegistry() const { return m_textureRegistry; }
        [[nodiscard]] RHIUiOverlayDynamicBufferTelemetry GetDynamicBufferTelemetry() const;
        // Phase-0 font-atlas accounting: page texture uploads and bytes.
        [[nodiscard]] uint64_t GetFontAtlasPageUploadCount() const { return m_fontAtlas.GetPageUploadCount(); }
        [[nodiscard]] uint64_t GetFontAtlasUploadedByteCount() const { return m_fontAtlas.GetUploadedByteCount(); }
        void SetTextureRegistry(RHIUiTextureRegistry* textureRegistry);
        void InvalidateFontAtlas(uint64_t retireFrameId);
        void ReleaseRetiredResourcesUpTo(uint64_t completedFrameId);

    private:
        RHIUiOverlayRecordingResult RecordInternal(
            RHICommandBuffer& commandBuffer,
            const UiDrawDataSnapshot& snapshot,
            size_t frameResourceSlot = 0u,
            bool bindPreparedDynamicBuffers = false,
            RHIUiCommandFilter filter = RHIUiCommandFilter::All);
        bool BindPreparedDynamicBuffers(
            size_t frameResourceSlot,
            const UiDrawDataSnapshot& snapshot,
            RHICommandBuffer& commandBuffer,
            std::string& errorMessage);
        bool EnsureDynamicBuffers(
            size_t frameResourceSlot,
            RHIDevice& device,
            size_t vertexBytes,
            size_t indexBytes,
            std::string& errorMessage);
        bool EnsureGraphicsPipeline(
            RHIDevice& device,
            const RHIRenderTargetLayoutDesc& renderTargetLayout,
            std::string& errorMessage);
        // Creates the mask-write/test/clear variants for the stencil layers in this snapshot. No-op when the UI pass has
        // no depth-stencil attachment, in which case mask commands are skipped rather than drawn as colour.
        bool EnsureStencilPipelines(
            RHIDevice& device,
            const UiDrawDataSnapshot& snapshot,
            std::string& errorMessage);
        bool EnsureRegisteredTextureBindingSets(
            RHIDevice& device,
            const UiDrawDataSnapshot& snapshot,
            std::string& errorMessage);
        bool PrepareDrawCommands(
            const UiDrawDataSnapshot& snapshot,
            size_t frameResourceSlot,
            uint64_t contentSignature,
            std::string& errorMessage);
        // A command whose texture cannot be resolved is skipped while recording the
        // draw loop. That was silent, which made a single unregistered texture look
        // like a rendering bug in the UI itself. Reports each texture id once.
        void ReportUnresolvedDrawTexture(uint64_t packedTextureId, uint32_t elementCount);
        std::unordered_set<uint64_t> m_reportedUnresolvedTextures;
        bool UploadDynamicBuffers(
            size_t frameResourceSlot,
            const UiDrawDataSnapshot& snapshot,
            std::string& errorMessage,
            uint64_t& uploadedVertexBytes,
            uint64_t& uploadedIndexBytes);
        void RecordDynamicBufferUploadVisibilityBarrier(
            size_t frameResourceSlot,
            RHICommandBuffer& commandBuffer);

        RHIUiFontAtlas m_fontAtlas;
        NLS::UI::UIRenderEffect m_lastEffect {};
        RHIUiTextureRegistry* m_textureRegistry = nullptr;
        uint64_t m_pipelineDeviceCacheIdentity = 0u;
        std::shared_ptr<RHIBindingLayout> m_fontAtlasBindingLayout;
        std::shared_ptr<RHIPipelineLayout> m_pipelineLayout;
        std::shared_ptr<RHIShaderModule> m_vertexShaderModule;
        std::shared_ptr<RHIShaderModule> m_fragmentShaderModule;
        std::shared_ptr<RHIGraphicsPipeline> m_graphicsPipeline;
        // Stencil mask pipelines, created on prepare when the UI pass has a depth-stencil attachment. Mask writes
        // increment the parent reference; content tests EQUAL (or NOT_EQUAL for an inverted mask).
        std::unordered_map<uint32_t, std::shared_ptr<RHIGraphicsPipeline>> m_maskWritePipelines;
        std::unordered_map<uint64_t, std::shared_ptr<RHIGraphicsPipeline>> m_maskTestPipelines;
        std::shared_ptr<RHIGraphicsPipeline> m_maskClearPipeline;
        bool m_stencilSupported = false;
        struct DynamicBufferSet
        {
            struct PreparedDrawCommand
            {
                uint32_t elementCount = 0u;
                uint32_t firstIndex = 0u;
                int32_t vertexOffset = 0;
                float clipRect[4] {};
                uint32_t clipTextureIndex = 0u;
                uint32_t maskStackIndex = NLS::UI::UIMaskStackNone;
                uint32_t stencilWriteRef = 0u;
                bool stencilClear = false;
                bool usesFontAtlas = false;
                int32_t scissorX = 0;
                int32_t scissorY = 0;
                uint32_t scissorWidth = 0u;
                uint32_t scissorHeight = 0u;
                UiTextureId textureId {};
                NLS::UI::UIRenderEffect effect {};
                std::shared_ptr<RHIBindingSet> bindingSet;
            };

            std::shared_ptr<RHIBuffer> vertexBuffer;
            std::shared_ptr<RHIBuffer> indexBuffer;
            size_t vertexBufferCapacityBytes = 0u;
            size_t indexBufferCapacityBytes = 0u;
            uint64_t preparedFrameId = 0u;
            uint64_t preparedContentSignature = 0u;
            uint64_t preparedDeviceGeneration = 0u;
            uint64_t deviceCacheIdentity = 0u;
            uint32_t preparedVertexCount = 0u;
            uint32_t preparedIndexCount = 0u;
            // True when this prepare created or recreated either GPU buffer; the prefix is not present then, so the
            // first upload of the frame must be a full one.
            bool gpuBuffersRecreated = false;
            const UiDrawDataSnapshot* preparedSnapshotAddress = nullptr;
            std::shared_ptr<const RHIUiCommandStreamSnapshot> stagedStream;
            std::shared_ptr<UiDrawDataSnapshot> stagedDrawData;
            const RHIUiCommandStreamSnapshot* preparedStream = nullptr;
            std::shared_ptr<const UiDrawDataSnapshot> preparedStreamDrawData;
            bool hasPreparedSnapshot = false;
            std::shared_ptr<RHIGraphicsPipeline> preparedGraphicsPipeline;
            std::vector<std::shared_ptr<RHITextureView>> preparedFontAtlasTextureViews;
            std::vector<std::shared_ptr<RHITextureView>> preparedFontAtlasUploadedTextureViews;
            std::vector<std::shared_ptr<RHITextureView>> preparedRegisteredTextureViews;
            std::vector<PreparedDrawCommand> preparedDrawCommands;
        };
        mutable std::mutex m_mutex;
        std::unordered_map<size_t, DynamicBufferSet> m_dynamicBuffersByFrameSlot;
        std::shared_ptr<RHIBindingLayout> m_clipBindingLayout;
        std::shared_ptr<RHIBindingSet> m_clipBindingSet;
        std::shared_ptr<RHITexture> m_clipTexture;
        std::shared_ptr<RHITextureView> m_clipTextureView;
        uint32_t m_clipTextureEntryCount = 0u;
        std::shared_ptr<RHITexture> m_offscreenColorTexture;
        std::shared_ptr<RHITextureView> m_offscreenColorView;
        std::shared_ptr<RHITexture> m_offscreenEffectLayerTexture;
        std::shared_ptr<RHITextureView> m_offscreenEffectLayerView;
        uint32_t m_offscreenEffectLayerWidth = 0u;
        uint32_t m_offscreenEffectLayerHeight = 0u;
        TextureFormat m_offscreenEffectLayerFormat {};
        TextureColorSpace m_offscreenEffectLayerColorSpace {};
        uint32_t m_offscreenWidth = 0u;
        uint32_t m_offscreenHeight = 0u;
        TextureFormat m_offscreenFormat = TextureFormat::RGBA8;
        TextureColorSpace m_offscreenColorSpace = TextureColorSpace::Linear;
        std::shared_ptr<RHIBuffer> m_effectVertexBuffer;
        std::shared_ptr<RHIBuffer> m_effectIndexBuffer;
        std::shared_ptr<RHIBindingSet> m_effectSourceBindingSet;
        std::shared_ptr<RHIBindingSet> m_effectLayerBindingSet;
        std::shared_ptr<RHITextureView> m_effectLayerView;
        std::shared_ptr<RHITextureView> m_effectSourceView;
        RHIUiOverlayDynamicBufferTelemetry m_dynamicBufferTelemetry;
        // UIOverlay passes are deliberately serial today; these scratch buffers are reused across prepares.
        std::vector<UiDrawVertex> m_cpuVertices;
        std::vector<uint32_t> m_cpuIndices;
    };
}
