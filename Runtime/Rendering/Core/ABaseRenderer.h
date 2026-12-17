#pragma once

#include <atomic>
#include <cstdint>
#include <list>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <type_traits>
#include <vector>

#include "Rendering/Core/IRenderer.h"
#include "Rendering/Core/RenderClearValues.h"
#include "Rendering/Core/RendererStats.h"
#include "Rendering/Context/RenderScenePackage.h"
#include "Rendering/Data/DrawableObjectDescriptor.h"
#include "Rendering/Data/FrameInfo.h"
#include "Rendering/Data/PipelineState.h"
#include "Rendering/FrameGraph/FrameGraphExecutionContext.h"
#include "Rendering/Resources/IMesh.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/Texture2D.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIEnums.h"
#include "Rendering/Entities/Drawable.h"
#include "Rendering/Settings/EPixelDataFormat.h"
#include "Rendering/Settings/EPixelDataType.h"
#include <Math/Vector4.h>
#include "RenderDef.h"

namespace NLS::Render
{
    class Framebuffer;
    class MultiFramebuffer;
    class UniformBuffer;
}

namespace NLS::Render
{
    struct RHIBindingLayoutDesc;
    struct RHIBindingSetDesc;
    class RHIBindingLayout;
    class RHIBindingSet;
    class RHIGraphicsPipeline;
    class RHIDevice;
    class RHICommandBuffer;
    class RHITextureView;
    struct RHIFrameContext;
    class RHIMesh;
}

namespace NLS::Render
{
    struct MaterialPipelineStateOverrides;
}

namespace NLS::Render
{
/**
 * A simple base renderer that doesn't handle any object binding, but provide a strong base for other renderers
 * to implement their own logic.
 */
class NLS_RENDER_API ABaseRenderer : public IRenderer
{
public:
    using PipelineState = PipelineState;
    using Texture2D = Texture2D;

    struct ExplicitUniformBufferBindingDesc
    {
        uint32_t set = 0u;
        uint32_t registerSpace = 0u;
        uint32_t binding = 0u;
        uint64_t range = 0u;
        ShaderStageMask stageMask = ShaderStageMask::AllGraphics;
        std::string entryName;
        std::string layoutDebugName;
        std::string setDebugName;
        std::string snapshotDebugName;
    };

    ABaseRenderer(Driver& p_driver);
    virtual ~ABaseRenderer();

    virtual void BeginFrame(const FrameDescriptor& p_frameDescriptor);
    virtual void EndFrame();
    static bool TryBeginGlobalFrameForBackgroundPreview();
    static void EndGlobalFrameForBackgroundPreview();
    virtual void BeginFrameForBackgroundPreview(const FrameDescriptor& p_frameDescriptor);
    virtual void AbortFrameForBackgroundPreview();

    const FrameDescriptor& GetFrameDescriptor() const;
    Driver& GetDriver();
    const Driver& GetDriver() const;
    PipelineState CreatePipelineState() const;

    /**
     * Retires every frame this renderer published before its state is destroyed.
     *
     * A published frame carries a prepared-scene builder that captures the
     * renderer, its frame-object binding provider and its scene state by raw
     * pointer, and the render thread may still be inside that builder. Destroying
     * any of that state first leaves the render thread dereferencing freed memory,
     * which can block it permanently and, in turn, block the join in driver
     * shutdown.
     *
     * Must run as the first statement of the first destructor body in the most
     * derived renderer, because every later step - releasing shaders, pipelines,
     * GPU resources or the binding provider - is exactly what this drain is
     * protecting.
     */
    void DrainPublishedFramesBeforeTeardown();
    bool IsDrawing() const;
    bool IsFrameActive() const;
    bool SupportsEditorPickingReadback() const;
    bool HasActiveReadbackSource() const;
    void SetNextFramePostSubmitTextureReadback(PostSubmitTextureReadbackRequest request);
    bool WasLastThreadedFramePublished() const;
    /** @brief Identifies the frame accepted for this renderer, independently of other views.
     * @return The published frame ID, or zero if this frame was not published.
     */
    [[nodiscard]] uint64_t GetLastThreadedFrameId() const;
    bool IsRenderCoordinateInBounds(uint32_t p_x, uint32_t p_y) const;
    std::shared_ptr<NLS::Render::RHIBindingSet> CreateExplicitUniformBufferBindingSet(
        const NLS::Render::UniformBuffer& buffer,
        const ExplicitUniformBufferBindingDesc& desc) const;
    /**
     * Binds a sub-range of a caller-owned buffer without taking a snapshot of it.
     *
     * Callers that write one uniform block per draw into a per-frame ring use this
     * to avoid allocating and uploading a dedicated GPU buffer per draw, which is
     * what the snapshot-taking overload has to do to keep a shared buffer's value
     * alive until submission.
     */
    std::shared_ptr<NLS::Render::RHIBindingSet> CreateExplicitUniformBufferBindingSetAtOffset(
        const std::shared_ptr<NLS::Render::RHIBuffer>& buffer,
        uint64_t bufferOffset,
        uint64_t bufferRange,
        const ExplicitUniformBufferBindingDesc& desc) const;
    /**
     * Resolves (and caches) the binding layout a uniform-buffer binding desc needs.
     *
     * Resolving is keyed by a composed string, so a caller that binds the same
     * layout once per draw must hoist it out of its loop instead of paying for the
     * key construction and the cache lock every time.
     */
    std::shared_ptr<NLS::Render::RHIBindingLayout> ResolveExplicitUniformBufferBindingLayout(
        const ExplicitUniformBufferBindingDesc& desc) const;
    std::shared_ptr<NLS::Render::RHIBindingSet> CreateExplicitUniformBufferBindingSetWithLayout(
        const std::shared_ptr<NLS::Render::RHIBindingLayout>& layout,
        const std::shared_ptr<NLS::Render::RHIBuffer>& buffer,
        uint64_t bufferOffset,
        uint64_t bufferRange,
        const ExplicitUniformBufferBindingDesc& desc) const;
    bool BeginRecordedRenderPass(
        NLS::Render::Framebuffer* p_framebuffer,
        uint16_t p_width,
        uint16_t p_height,
        bool p_clearColor,
        bool p_clearDepth,
        bool p_clearStencil,
        const Maths::Vector4& p_clearValue = DefaultOpaqueClearColor());
    bool BeginRecordedRenderPass(
        NLS::Render::MultiFramebuffer* p_framebuffer,
        uint16_t p_width,
        uint16_t p_height,
        bool p_clearColor,
        bool p_clearDepth,
        bool p_clearStencil,
        const Maths::Vector4& p_clearValue = DefaultOpaqueClearColor());
    bool BeginRecordedRenderPass(
        NLS::Render::MultiFramebuffer* p_framebuffer,
        uint16_t p_width,
        uint16_t p_height,
        bool p_clearColor,
        bool p_clearDepth,
        bool p_clearStencil,
        bool p_writesDepthStencilAttachment,
        const Maths::Vector4& p_clearValue = DefaultOpaqueClearColor());
    bool BeginOutputRenderPass(
        uint16_t p_width,
        uint16_t p_height,
        bool p_clearColor,
        bool p_clearDepth,
        bool p_clearStencil,
        const Maths::Vector4& p_clearValue = DefaultOpaqueClearColor());
    bool BeginOutputRenderPass(
        uint16_t p_width,
        uint16_t p_height,
        bool p_clearColor,
        bool p_clearDepth,
        bool p_clearStencil,
        const std::shared_ptr<RHITextureView>& p_depthStencilView,
        bool p_writesDepthStencilAttachment,
        const Maths::Vector4& p_clearValue = DefaultOpaqueClearColor());
    void EndRecordedRenderPass();
    void EndOutputRenderPass(bool p_startedRecordedPass);

    void ReadPixels(
        uint32_t p_x,
        uint32_t p_y,
        uint32_t p_width,
        uint32_t p_height,
        EPixelDataFormat p_format,
        EPixelDataType p_type,
        void* p_data) const;
    RHIReadbackResult ReadPixelsChecked(
        uint32_t p_x,
        uint32_t p_y,
        uint32_t p_width,
        uint32_t p_height,
        EPixelDataFormat p_format,
        EPixelDataType p_type,
        void* p_data) const;
    RHIReadbackResult BeginReadPixels(
        uint32_t p_x,
        uint32_t p_y,
        uint32_t p_width,
        uint32_t p_height,
        EPixelDataFormat p_format,
        EPixelDataType p_type,
        void* p_data) const;

    virtual void Clear(
        bool p_colorBuffer,
        bool p_depthBuffer,
        bool p_stencilBuffer,
        const Maths::Vector4& p_color = Maths::Vector4::Zero);

    virtual void DrawEntity(
        PipelineState p_pso,
        const Drawable& p_drawable,
        std::string_view lightMode = "Forward");
    void DrawEntity(
        const Drawable& p_drawable,
        MaterialPipelineStateOverrides pipelineOverrides = {},
        EComparaisonAlgorithm depthCompareOverride = EComparaisonAlgorithm::LESS,
        std::string_view lightMode = "Forward");

    /**
     * Record a draw call using Formal RHI directly to the command buffer.
     * This gives the renderer direct control over command recording on the
     * explicit RHI path.
     * Returns true if the draw was recorded using Formal RHI, false otherwise.
     */
    bool RecordDrawExplicit(
        const Drawable& p_drawable,
        MaterialPipelineStateOverrides pipelineOverrides = {},
        EComparaisonAlgorithm depthCompareOverride = EComparaisonAlgorithm::LESS,
        std::string_view lightMode = "Forward");
    uint64_t GetExplicitUniformBindingSetCreationCount() const;
    uint64_t GetExplicitUniformSnapshotBufferCreationCount() const;

protected:
    class NLS_RENDER_API PreparedFrameScope final
    {
    public:
        PreparedFrameScope(
            const ABaseRenderer& renderer,
            const FrameDescriptor& frame,
            PipelineState pipelineState);
        ~PreparedFrameScope();

        PreparedFrameScope(const PreparedFrameScope&) = delete;
        PreparedFrameScope& operator=(const PreparedFrameScope&) = delete;

    private:
        friend class ABaseRenderer;
        const ABaseRenderer* m_renderer;
        const FrameDescriptor& m_frame;
        PipelineState m_pipelineState;
        const PreparedFrameScope* m_previous;
        std::shared_ptr<RHIBindingSet> m_previousPassBindingSet;
    };

    virtual std::optional<NLS::Render::RenderFramePacket> BuildRenderFramePacket(
        const FrameDescriptor& frameDescriptor) const;
    virtual NLS::Render::RenderSceneBuildCommand BuildRenderSceneCommand(
        const NLS::Render::RenderFramePacket& packet);
    void SetPendingRenderFramePacket(
        NLS::Render::RenderFramePacket packet);
    void SetPendingRenderSceneCommand(
        NLS::Render::RenderSceneBuildCommand renderSceneBuilder);
    virtual bool TryPublishThreadedFrame();
    virtual void OnThreadedFramePublished(uint64_t publishedFrameId);
    virtual void OnThreadedFramePublishFailed();
    virtual RendererStats* GetMutableRendererStats() const;
    struct PreparedRecordedDraw
    {
        std::shared_ptr<RHICommandBuffer> commandBuffer;
        std::shared_ptr<RHIGraphicsPipeline> pipeline;
        std::shared_ptr<RHIBindingSet> frameBindingSet;
        std::shared_ptr<RHIBindingSet> objectBindingSet;
        std::shared_ptr<RHIBindingSet> passBindingSet;
        std::shared_ptr<RHIBindingSet> materialBindingSet;
        std::shared_ptr<RHIMesh> mesh;
        uint32_t instanceCount = 0u;
        uint32_t vertexStart = 0u;
        uint32_t vertexCount = 0u;
        ObjectDrawConstants objectConstants;
        bool usesObjectIndex = false;
        bool objectBindingImmutable = false;
        std::shared_ptr<const void> materialResourceOwner;
    };

    virtual bool PrepareRecordedDraw(
        PipelineState p_pso,
        const Drawable& p_drawable,
        PreparedRecordedDraw& outDraw) const;
    virtual bool PrepareRecordedDraw(
        PipelineState p_pso,
        const Drawable& p_drawable,
        std::string_view lightMode,
        PreparedRecordedDraw& outDraw) const;
    virtual bool PrepareRecordedDraw(
        const Drawable& p_drawable,
        MaterialPipelineStateOverrides pipelineOverrides,
        EComparaisonAlgorithm depthCompareOverride,
        PreparedRecordedDraw& outDraw) const;
    virtual bool PrepareRecordedDraw(
        const Drawable& p_drawable,
        MaterialPipelineStateOverrides pipelineOverrides,
        EComparaisonAlgorithm depthCompareOverride,
        std::string_view lightMode,
        PreparedRecordedDraw& outDraw) const;
    bool PrepareRecordedDraw(
        const Drawable& p_drawable,
        Material& effectiveMaterial,
        MaterialPipelineStateOverrides pipelineOverrides,
        EComparaisonAlgorithm depthCompareOverride,
        std::string_view lightMode,
        PreparedRecordedDraw& outDraw) const;
    virtual void BindPreparedGraphicsPipeline(const PreparedRecordedDraw& preparedDraw) const;
    virtual void BindPreparedMaterialBindingSet(const PreparedRecordedDraw& preparedDraw) const;
    virtual void SubmitPreparedDraw(const PreparedRecordedDraw& preparedDraw) const;
    bool QueueThreadedRecordedDraw(PreparedRecordedDraw preparedDraw);
    /**
     * Recorded-draw overload that writes into a caller-owned command list instead
     * of the renderer-wide frame scratch. The threaded deferred path uses this so
     * a frame's recorded draws can be owned by its prepared-render-scene builder
     * rather than by shared renderer state.
     */
    bool QueueThreadedRecordedDraw(
        PreparedRecordedDraw preparedDraw,
        std::vector<RecordedDrawCommandInput>& outCommands);
    void ClearPreparedRecordedDrawStaticBaseCache() const;
#if defined(NLS_ENABLE_TEST_HOOKS)
    size_t GetPreparedRecordedDrawStaticBaseCacheSizeForTesting() const;
    size_t GetPreparedRecordedDrawStaticBaseStableIndexSizeForTesting() const;
    size_t GetPreparedRecordedDrawStaticBaseRevisionIndexSizeForTesting() const;
    uint64_t GetPreparedRecordedDrawStaticBaseFullKeyBuildCountForTesting() const;
    uint64_t GetPreparedRecordedDrawStaticBaseLruSpliceCountForTesting() const;
    uint64_t GetPreparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting() const;
    static size_t GetPreparedRecordedDrawStaticBaseCacheMaxEntriesForTesting();
    static size_t GetPreparedRecordedDrawStaticBaseRevisionIndexMaxEntriesForTesting();
    static bool IsPreparedRecordedDrawStaticBaseRevisionLookupKeyCompactForTesting();
    static size_t GetPreparedRecordedDrawStaticBaseRevisionLookupKeySizeForTesting();
    static size_t GetPreparedRecordedDrawStaticBaseRevisionLookupKeyMaxSizeForTesting();
    void SetPreparedRecordedDrawStaticBaseRevisionDigestMaskForTesting(uint64_t mask) const;
    static uint64_t GetPreparedRecordedDrawStaticBaseCacheMaxFrameAgeForTesting();
    static size_t GetPreparedRecordedDrawStaticBaseCacheAgeSweepBudgetForTesting();
    size_t AdvancePreparedRecordedDrawStaticBaseCacheForTesting(uint64_t frameCount) const;
#endif
    NLS::Render::FrameGraphExecutionContext CreateFrameGraphExecutionContext() const;
    std::shared_ptr<NLS::Render::RHICommandBuffer> GetActiveExplicitCommandBuffer() const;
    std::shared_ptr<NLS::Render::RHIDevice> GetExplicitDevice() const;
    void SetActivePreparedPassBindingSet(const std::shared_ptr<NLS::Render::RHIBindingSet>& bindingSet);
    void CaptureRecordedPassAttachmentViews(const NLS::Render::RHIRenderPassDesc& renderPassDesc);
    bool BeginSingleTargetRenderPass(
        NLS::Render::Framebuffer* p_framebuffer,
        uint16_t p_width,
        uint16_t p_height,
        bool p_clearColor,
        bool p_clearDepth,
        bool p_clearStencil,
        const std::shared_ptr<RHITextureView>& p_depthStencilViewOverride,
        bool p_writesDepthStencilAttachment,
        const Maths::Vector4& p_clearValue);

    FrameDescriptor m_frameDescriptor;
    Driver& m_driver;
    Texture2D* m_emptyTexture;
    PipelineState m_basePipelineState;
    bool m_isDrawing;
    bool m_frameActive = false;
    bool m_globalFrameReleaseDeferred = false;
    bool m_recordedRenderPassActive = false;
    std::optional<RenderFramePacket> m_pendingRenderFramePacket;
    RenderSceneBuildCommand m_pendingRenderSceneCommand;
    std::vector<PostSubmitTextureReadbackRequest> m_nextFramePostSubmitTextureReadbacks;
    uint64_t m_lastThreadedFrameId = 0u;
    std::vector<RecordedDrawCommandInput> m_threadedRecordedDrawCommands;
    std::vector<std::shared_ptr<NLS::Render::RHITextureView>> m_activeRecordedPassColorViews;
    std::shared_ptr<NLS::Render::RHITextureView> m_activeRecordedPassDepthStencilView;

private:
    void BeginFrameInternal(const FrameDescriptor& p_frameDescriptor, bool globalFrameAlreadyAcquired);
    const PreparedFrameScope* FindPreparedFrameScope() const;
    const FrameDescriptor& GetDrawFrameDescriptor() const;

    struct PreparedRecordedDrawStaticBaseCacheKey
    {
        uint64_t deviceIdentity = 0u;
        NativeBackendType backend = NativeBackendType::None;
        uint64_t materialInstanceId = 0u;
        uint64_t materialParameterRevision = 0u;
        uint64_t materialRenderStateRevision = 0u;
        uint64_t materialBindingRevision = 0u;
        uint64_t materialShaderInstanceId = 0u;
        uint64_t materialShaderGeneration = 0u;
        uint64_t meshInstanceId = 0u;
        uint64_t meshContentRevision = 0u;
        uintptr_t passBindingSetAddress = 0u;
        EPrimitiveMode primitiveMode = EPrimitiveMode::TRIANGLES;
        EComparaisonAlgorithm depthCompareOverride = EComparaisonAlgorithm::LESS;
        PipelineState pipelineState {};
        MaterialPipelineStateOverrides pipelineOverrides {};

        bool operator==(const PreparedRecordedDrawStaticBaseCacheKey& rhs) const;
    };
    struct PreparedRecordedDrawStaticBaseCacheKeyHash
    {
        size_t operator()(const PreparedRecordedDrawStaticBaseCacheKey& key) const;
    };
    struct PreparedRecordedDrawStaticBaseStableKey
    {
        uint64_t deviceIdentity = 0u;
        NativeBackendType backend = NativeBackendType::None;
        uint64_t materialInstanceId = 0u;
        uint64_t materialShaderInstanceId = 0u;
        uint64_t meshInstanceId = 0u;
        uintptr_t passBindingSetAddress = 0u;
        EPrimitiveMode primitiveMode = EPrimitiveMode::TRIANGLES;
        EComparaisonAlgorithm depthCompareOverride = EComparaisonAlgorithm::LESS;
        PipelineState pipelineState {};
        MaterialPipelineStateOverrides pipelineOverrides {};

        bool operator==(const PreparedRecordedDrawStaticBaseStableKey& rhs) const;
    };
    struct PreparedRecordedDrawStaticBaseStableKeyHash
    {
        size_t operator()(const PreparedRecordedDrawStaticBaseStableKey& key) const;
    };
    struct PreparedRecordedDrawStaticBaseRevisionKey
    {
        StaticDrawSceneIdentity stableSceneIdentity;
        uint64_t groupIdentity = DrawableObjectDescriptor::kInvalidStaticDrawGroupIdentity;
        uint64_t deviceIdentity = 0u;
        uintptr_t passBindingSetAddress = 0u;
        uint64_t pipelineStateBits = 0u;
        uint64_t pipelineOverridesDigest = 0u;
        uint64_t lightModeDigest = 0u;
        NativeBackendType backend = NativeBackendType::None;
        EPrimitiveMode primitiveMode = EPrimitiveMode::TRIANGLES;
        EComparaisonAlgorithm depthCompareOverride = EComparaisonAlgorithm::LESS;

        bool operator==(const PreparedRecordedDrawStaticBaseRevisionKey& rhs) const = default;
    };
    static constexpr size_t kPreparedRecordedDrawStaticBaseRevisionLookupKeyMaxSize = 80u;
    static_assert(std::is_trivially_copyable_v<PreparedRecordedDrawStaticBaseRevisionKey>);
    static_assert(std::is_standard_layout_v<PreparedRecordedDrawStaticBaseRevisionKey>);
    static_assert(
        sizeof(PreparedRecordedDrawStaticBaseRevisionKey) <=
        kPreparedRecordedDrawStaticBaseRevisionLookupKeyMaxSize);
    struct PreparedRecordedDrawStaticBaseRevisionKeyHash
    {
        size_t operator()(const PreparedRecordedDrawStaticBaseRevisionKey& key) const;
    };
    struct PreparedRecordedDrawStaticBaseRevisionExactState
    {
        PipelineState pipelineState {};
        MaterialPipelineStateOverrides pipelineOverrides {};
        std::string lightMode;
    };
    struct PreparedRecordedDrawStaticBaseRevisionStamp
    {
        uint64_t cachedCommandBuildSerial = 0u;
        uint64_t meshInstanceId = 0u;
        uint64_t meshContentRevision = 0u;
        uint64_t materialInstanceId = 0u;
        uint64_t materialParameterRevision = 0u;
        uint64_t materialRenderStateRevision = 0u;
        uint64_t materialBindingRevision = 0u;
        uint64_t shaderInstanceId = 0u;
        uint64_t shaderGeneration = 0u;
        uint64_t transformRevision = 0u;
        uint64_t liveMeshInstanceId = 0u;
        uint64_t liveMeshContentRevision = 0u;
        uint64_t effectiveMaterialInstanceId = 0u;
        uint64_t effectiveMaterialParameterRevision = 0u;
        uint64_t effectiveMaterialRenderStateRevision = 0u;
        uint64_t effectiveMaterialBindingRevision = 0u;
        uint64_t effectiveShaderInstanceId = 0u;
        uint64_t effectiveShaderGeneration = 0u;
        bool allowsSingleObjectDataReuse = false;

        bool operator==(const PreparedRecordedDrawStaticBaseRevisionStamp& rhs) const = default;
    };
    struct PreparedRecordedDrawStaticBase
    {
        std::shared_ptr<RHIGraphicsPipeline> pipeline;
        std::shared_ptr<RHIBindingSet> materialBindingSet;
        std::shared_ptr<RHIBindingSet> passBindingSet;
        std::shared_ptr<RHIMesh> mesh;
        std::shared_ptr<const void> materialResourceOwner;
        int gpuInstances = 0;
        uint64_t lastUsedFrame = 0u;
        uint64_t observedUseFrame = 0u;
        std::list<PreparedRecordedDrawStaticBaseCacheKey>::iterator lruIterator {};
        bool lruLinked = false;
        std::unordered_set<
            PreparedRecordedDrawStaticBaseRevisionKey,
            PreparedRecordedDrawStaticBaseRevisionKeyHash> revisionKeys;
    };
    struct PreparedRecordedDrawStaticBaseRevisionIndexEntry
    {
        PreparedRecordedDrawStaticBaseRevisionExactState exactState;
        PreparedRecordedDrawStaticBaseRevisionStamp stamp;
        PreparedRecordedDrawStaticBaseCacheKey fullKey;
        std::shared_ptr<PreparedRecordedDrawStaticBase> preparedBase;
        const Material* material = nullptr;
        const Mesh* mesh = nullptr;
        const Shader* shader = nullptr;
        uint64_t lastUsedFrame = 0u;
        uint64_t observedUseFrame = 0u;
        std::list<PreparedRecordedDrawStaticBaseRevisionKey>::iterator lruIterator {};
        bool lruLinked = false;
    };

    std::shared_ptr<const PreparedRecordedDrawStaticBase> ResolvePreparedRecordedDrawStaticBase(
        const char* preparationPath,
        const Drawable& drawable,
        Material& material,
        const MaterialPipelineStateOverrides& pipelineOverrides,
        EComparaisonAlgorithm depthCompareOverride,
        const PipelineState& pipelineState,
        std::string_view lightMode) const;
    void EraseStalePreparedRecordedDrawStaticBaseEntries(
        const PreparedRecordedDrawStaticBaseCacheKey& currentKey) const;
    void ErasePreparedRecordedDrawStaticBaseEntry(
        const PreparedRecordedDrawStaticBaseCacheKey& key) const;
    void IndexPreparedRecordedDrawStaticBaseEntry(
        const PreparedRecordedDrawStaticBaseCacheKey& key) const;
    void RefreshPreparedRecordedDrawStaticBaseRevisionIndex(
        const PreparedRecordedDrawStaticBaseRevisionKey& revisionKey,
        const PreparedRecordedDrawStaticBaseRevisionStamp& revisionStamp,
        const PreparedRecordedDrawStaticBaseCacheKey& fullKey,
        const PipelineState& pipelineState,
        const MaterialPipelineStateOverrides& pipelineOverrides,
        std::string_view lightMode,
        const Material& material,
        const Mesh& mesh,
        const Shader& shader) const;
    void ErasePreparedRecordedDrawStaticBaseRevisionIndexEntry(
        const PreparedRecordedDrawStaticBaseRevisionKey& revisionKey) const;
    void TrimPreparedRecordedDrawStaticBaseRevisionIndex(bool includeFrameAgeSweep) const;
    void LinkPreparedRecordedDrawStaticBaseEntry(
        const PreparedRecordedDrawStaticBaseCacheKey& key,
        PreparedRecordedDrawStaticBase& entry) const;
    void TouchPreparedRecordedDrawStaticBaseEntry(PreparedRecordedDrawStaticBase& entry) const;

    // Cache and LRU mutations require m_preparedResourceCacheMutex. A linked
    // entry owns a live list iterator until removal clears its membership.
    void SplicePreparedRecordedDrawStaticBaseLruToBack(
        PreparedRecordedDrawStaticBase& entry) const;
    void SplicePreparedRecordedDrawStaticBaseRevisionLruToBack(
        PreparedRecordedDrawStaticBaseRevisionIndexEntry& entry) const;
    void TrimPreparedRecordedDrawStaticBaseCache(bool includeFrameAgeSweep) const;
    void ClearPreparedRecordedDrawStaticBaseCacheLocked() const;
    void InvalidateExplicitDeviceDependentCachesIfNeeded() const;
    static PreparedRecordedDrawStaticBaseStableKey BuildPreparedRecordedDrawStaticBaseStableKey(
        const PreparedRecordedDrawStaticBaseCacheKey& key);
    PreparedRecordedDrawStaticBaseRevisionKey BuildPreparedRecordedDrawStaticBaseRevisionKey(
        const DrawableObjectDescriptor& descriptor,
        const std::shared_ptr<RHIDevice>& device,
        const MaterialPipelineStateOverrides& pipelineOverrides,
        EComparaisonAlgorithm depthCompareOverride,
        const PipelineState& pipelineState,
        const std::shared_ptr<RHIBindingSet>& activePassBindingSet,
        EPrimitiveMode primitiveMode,
        std::string_view lightMode) const;
    static PreparedRecordedDrawStaticBaseRevisionStamp BuildPreparedRecordedDrawStaticBaseRevisionStamp(
        const DrawableObjectDescriptor& descriptor,
        const Mesh& mesh,
        const Material& material,
        const Shader& shader);
    static bool MatchesPreparedRecordedDrawStaticBaseRevisionExactState(
        const PreparedRecordedDrawStaticBaseRevisionExactState& exactState,
        const PipelineState& pipelineState,
        const MaterialPipelineStateOverrides& pipelineOverrides,
        std::string_view lightMode);
    static bool MatchesPreparedRecordedDrawStaticBaseRevisionStamp(
        const PreparedRecordedDrawStaticBaseRevisionStamp& stamp,
        const DrawableObjectDescriptor& descriptor,
        const Mesh& mesh,
        const Material& material,
        const Shader& shader);
    static bool HasCompleteTrustedPreparedRecordedDrawStaticBaseRevision(
        const DrawableObjectDescriptor& descriptor);
    static PreparedRecordedDrawStaticBaseCacheKey BuildPreparedRecordedDrawStaticBaseCacheKey(
        const Drawable& drawable,
        const Material& material,
        const std::shared_ptr<RHIDevice>& device,
        const MaterialPipelineStateOverrides& pipelineOverrides,
        EComparaisonAlgorithm depthCompareOverride,
        const PipelineState& pipelineState,
        const std::shared_ptr<RHIBindingSet>& passBindingSet,
        const Shader* effectiveShader);
    static void PopulatePreparedRecordedDrawFromStaticBase(
        PreparedRecordedDraw& outDraw,
        std::shared_ptr<RHICommandBuffer> commandBuffer,
        const Drawable& drawable,
        const PreparedRecordedDrawStaticBase& staticBase);
    std::shared_ptr<RHIBindingSet> CreateExplicitUniformBufferBindingSetForSnapshot(
        const NLS::Render::UniformBuffer& buffer,
        const ExplicitUniformBufferBindingDesc& desc,
        const std::shared_ptr<RHIBuffer>& snapshotBuffer,
        uint64_t snapshotOffset = 0u) const;

    static std::atomic_bool s_isDrawing;
    static const PreparedFrameScope*& CurrentPreparedFrameScope();
    // BeginFrame maintenance and prepared builders can run on different threads.
    mutable std::mutex m_preparedResourceCacheMutex;
    mutable std::unordered_map<
        PreparedRecordedDrawStaticBaseCacheKey,
        std::shared_ptr<PreparedRecordedDrawStaticBase>,
        PreparedRecordedDrawStaticBaseCacheKeyHash> m_preparedRecordedDrawStaticBaseCache;
    mutable std::unordered_map<
        PreparedRecordedDrawStaticBaseStableKey,
        PreparedRecordedDrawStaticBaseCacheKey,
        PreparedRecordedDrawStaticBaseStableKeyHash> m_preparedRecordedDrawStaticBaseStableIndex;
    mutable std::unordered_map<
        PreparedRecordedDrawStaticBaseRevisionKey,
        PreparedRecordedDrawStaticBaseRevisionIndexEntry,
        PreparedRecordedDrawStaticBaseRevisionKeyHash> m_preparedRecordedDrawStaticBaseRevisionIndex;
    mutable std::list<PreparedRecordedDrawStaticBaseRevisionKey>
        m_preparedRecordedDrawStaticBaseRevisionLruKeys;
    mutable std::list<PreparedRecordedDrawStaticBaseCacheKey> m_preparedRecordedDrawStaticBaseLruKeys;
#if defined(NLS_ENABLE_TEST_HOOKS)
    mutable uint64_t m_preparedRecordedDrawStaticBaseFullKeyBuildCountForTesting = 0u;
    mutable uint64_t m_preparedRecordedDrawStaticBaseLruSpliceCountForTesting = 0u;
    mutable uint64_t m_preparedRecordedDrawStaticBaseGeneralCacheLookupCountForTesting = 0u;
    mutable uint64_t m_preparedRecordedDrawStaticBaseRevisionDigestMaskForTesting =
        (std::numeric_limits<uint64_t>::max)();
#endif
    mutable uint64_t m_preparedRecordedDrawStaticBaseCacheFrame = 0u;
    mutable uint64_t m_cachedExplicitDeviceIdentity = 0u;
    mutable NativeBackendType m_cachedExplicitDeviceBackend = NativeBackendType::None;
    mutable std::shared_ptr<RHIDevice> m_preparedRecordedDrawDevice;
    mutable std::unordered_map<std::string, std::weak_ptr<NLS::Render::RHIBindingLayout>> m_explicitUniformBindingLayouts;
    // Monotonic counters read per drawable by the capture path. They are
    // plain tallies with no invariant tying them to the cache, so they are
    // relaxed atomics rather than cache-guarded members: the capture path
    // took the prepared-resource-cache mutex twice per draw just to read
    // them, which is both unnecessary and a contention point with the game
    // thread's frame-boundary cache trim.
    mutable std::atomic<uint64_t> m_explicitUniformBindingSetCreationCount { 0u };
    mutable std::atomic<uint64_t> m_explicitUniformSnapshotBufferCreationCount { 0u };
};
}
